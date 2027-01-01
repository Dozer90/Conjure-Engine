---
kind: class
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [script_runtime.h](../script-runtime.md)

# script_runtime
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/script_runtime.h` |
| Source File Path | `engine/src/scripting/script_runtime.cpp` |
| C++ guides | [Scripting](../guides/index.md), [Scripts, components and the runtime](../guides/scripts-and-components.md) |

## Syntax

```cpp
class CONJURE_API script_runtime
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> script_runtime(
    std::unique_ptr&lt;<a href="../script-host/script-host.html">script_host</a>&gt; host);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~script_runtime();</code></td><td><code>destroy_all(false)</code> when instances are still alive, then shuts the host down.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ask_again</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::delegate</a>&lt;<span class="k">void</span>()&gt;</code></td><td><code class="signature">{}</code></td><td>Reconsider script references once the module operation has settled.</td></tr>
<tr><td>public</td><td><code class="signature">before_<wbr>create_<wbr>instances</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::<wbr>delegate</a>&lt;<wbr><span class="k">void</span>(std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../script-component/script-entry-id.html">script_<wbr>entry_<wbr>id</a>&gt;,<wbr> <span class="k">bool</span>)&gt;</code></td><td><code class="signature">{}</code></td><td>Prepare this batch of managed instances. Only the first batch of a flush starts a new wait period.</td></tr>
<tr><td>public</td><td><code class="signature">give_up</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::<wbr>delegate</a>&lt;<wbr><span class="k">void</span>(assets::<wbr>asset_<wbr>id)&gt;</code></td><td><code class="signature">{}</code></td><td>Release a pending script request before the editor cancels a deleted asset.</td></tr>
<tr><td>public</td><td><code class="signature">let_go_of</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::<wbr>delegate</a>&lt;<wbr><span class="k">void</span>(std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-type-id">assets::<wbr>asset_<wbr>type_<wbr>id</a>&gt;,<wbr> std::<wbr>vector&lt;<wbr><a href="../../assets/asset-types.html#symbol-asset-id">assets::<wbr>asset_<wbr>id</a>&gt; &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td>Append released ids to the cancellation list and suspend those types during detach.</td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Activity<wbr>Changes</code></td><td><code class="signature">std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Activity<wbr>Observers</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../ecs/observer/observer-id.html">ecs::<wbr>observer_<wbr>id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Activity<wbr>Processing</code></td><td><code class="signature">std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Activity<wbr>Slots<wbr>Off</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-i32">i32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Activity<wbr>Slots<wbr>On</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-i32">i32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Activity<wbr>Tags</code></td><td><code class="signature"><a href="../../core/containers/small-vector/small-vector.html">core::<wbr>small_<wbr>vector</a>&lt;<wbr>ecs::<wbr>component_<wbr>id,<wbr> <span class="mi">2</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Added<wbr>Observer</code></td><td><code class="signature"><a href="../../ecs/observer/observer-id.html">ecs::observer_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Assembly<wbr>Loaded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Assembly<wbr>Path</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Asset<wbr>Revision</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MAX_<wbr>FLUSH_<wbr>ITERATIONS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">8</span></code></td><td>Loops <code>flush_pending()</code> runs for creates and destroys requested from inside OnCreate/OnDestroy.</td></tr>
<tr><td>private</td><td><code class="signature">mBlobBuffer</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u8">u8</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Class<wbr>Callbacks</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClasses</code></td><td><code class="signature"><a href="../script-class-registry/script-class-registry.html">script_class_registry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Collision<wbr>Records</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../native-api/conjure-collision-record.html">conjure_<wbr>collision_<wbr>record</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Collision<wbr>Source</code></td><td><code class="signature">std::<wbr>function&lt;<wbr>std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="collision-event.html">collision_<wbr>event</a>&gt;()&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Creating<wbr>Entries</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../script-component/script-entry-id.html">script_<wbr>entry_<wbr>id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Creating<wbr>Requests</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../native-api/conjure-create-request.html">conjure_<wbr>create_<wbr>request</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Current<wbr>Phase</code></td><td><code class="signature"><a href="../native-api.html#symbol-script-phase">script_phase</a></code></td><td><code class="signature">script_<wbr>phase::<wbr>COUNT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Commands</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../../ecs/command-buffer/command-buffer.html">ecs::<wbr>command_<wbr>buffer</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Reserved</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>ecs::<wbr>entity,<wbr> <a href="script-runtime-deferred-reservation.html">deferred_<wbr>reservation</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Destroyed<wbr>Observer</code></td><td><code class="signature"><a href="../../ecs/observer/observer-id.html">ecs::observer_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dispatched<wbr>Start</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntityNames</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>ecs::<wbr>entity,<wbr> std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Faulted<wbr>Before<wbr>Mapped</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="script-runtime-faulted-slot.html">faulted_<wbr>slot</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFixedInput</code></td><td><code class="signature"><a href="script-runtime-fixed-input-edges.html">fixed_input_edges</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrameBlock</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../native-api/conjure-frame-block.html">conjure_<wbr>frame_<wbr>block</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Free<wbr>Query<wbr>Scopes</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="script-runtime-query-scope-state.html">query_<wbr>scope_<wbr>state</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Game<wbr>Code<wbr>Depth</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Has<wbr>Managed<wbr>Memory<wbr>Baseline</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../script-host/script-host.html">script_<wbr>host</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInFlush</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLiveAssets</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>i32,<wbr> std::<wbr>vector&lt;<wbr><a href="script-runtime-live-asset.html">live_<wbr>asset</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLoadCheck</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><a href="../../core/result/result.html">core::<wbr>result</a>&lt;<wbr><span class="k">void</span>&gt;(<span class="k">const</span> std::<wbr>filesystem::<wbr>path &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLockedAdds</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>ecs::<wbr>entity,<wbr> <a href="../../ecs/component/component-mask.html">ecs::<wbr>component_<wbr>mask</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Managed<wbr>Memory<wbr>Baseline</code></td><td><code class="signature"><a href="../native-api/conjure-managed-memory.html">conjure_managed_memory</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMode</code></td><td><code class="signature"><a href="../script-runtime.html#symbol-script-mode">script_mode</a></code></td><td><code class="signature">script_<wbr>mode::<wbr>EDIT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNameSource</code></td><td><code class="signature"><a href="entity-name-source.html">entity_name_source</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNativeApi</code></td><td><code class="signature"><a href="../native-api/conjure-native-api.html">conjure_native_api</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNextScopeId</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Creates</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="script-runtime-pending-create.html">pending_<wbr>create</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Destroy<wbr>Slots</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-i32">i32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Entity<wbr>Destroys</code></td><td><code class="signature">std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Locked<wbr>Sets</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>ecs::<wbr>entity,<wbr> <a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Processing<wbr>Activity</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mQueryCache</code></td><td><code class="signature"><a href="../../core/containers/flat-map/flat-map.html">core::<wbr>flat_<wbr>map</a>&lt;<wbr>query_<wbr>cache_<wbr>key,<wbr> <a href="../../ecs/query/query.html">ecs::<wbr>query</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mQueryScopes</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="script-runtime-query-scope-state.html">query_<wbr>scope_<wbr>state</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRegistry</code></td><td><code class="signature"><a href="../../ecs/component-registry/component-registry.html">ecs::<wbr>component_<wbr>registry</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReloadCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Removed<wbr>Observer</code></td><td><code class="signature"><a href="../../ecs/observer/observer-id.html">ecs::observer_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScratch</code></td><td><code class="signature"><a href="../../core/memory/frame-allocator/memory-frame-allocator.html">core::<wbr>memory::<wbr>frame_<wbr>allocator</a></code></td><td>—</td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Component<wbr>Id</code></td><td><code class="signature"><a href="../../ecs/component/component-id.html">ecs::component_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStatus</code></td><td><code class="signature"><a href="../script-host.html#symbol-script-host-status">script_host_status</a></code></td><td><code class="signature">script_<wbr>host_<wbr>status::<wbr>UNINITIALISED</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Stop<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStore</code></td><td><code class="signature"><a href="../script-component/script-store.html">script_store</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Time<wbr>Scale<wbr>Source</code></td><td><code class="signature">std::function&lt;<a href="../../core/types.html#symbol-f32">f32</a>()&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ui<wbr>Event<wbr>Source</code></td><td><code class="signature"><a href="ui-event-source.html">ui_event_source</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Warned<wbr>Mirror<wbr>Names</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Warned<wbr>Missing<wbr>Classes</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWorld</code></td><td><code class="signature"><a href="../../ecs/world/world.html">ecs::world</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Zombie<wbr>Assemblies</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">on_<wbr>asset_<wbr>write</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::<wbr>delegate</a>&lt;<wbr><span class="k">void</span>(ecs::<wbr>entity,<wbr> ecs::<wbr>component_<wbr>id,<wbr> <span class="k">bool</span>)&gt;</code></td><td><code class="signature">{}</code></td><td>Notifies the engine of an asset-bearing component touched by a script.</td></tr>
<tr><td>public</td><td><code class="signature">on_<wbr>component_<wbr>values_<wbr>dropped</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::delegate</a>&lt;<span class="k">void</span>()&gt;</code></td><td><code class="signature">{}</code></td><td>Fires during a load, before <code>on_reloaded</code>, when an [EcsComponent] struct lost a field that objects of the world had a value for. The fields it still has keep theirs.</td></tr>
<tr><td>public</td><td><code class="signature">on_<wbr>core_<wbr>entries_<wbr>filled</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::<wbr>delegate</a>&lt;<wbr><span class="k">void</span>(<a href="../native-api/conjure-native-api.html">conjure_<wbr>native_<wbr>api</a> &amp;table)&gt;</code></td><td><code class="signature">{}</code></td><td>Runs inside every <code>initialise()</code> once the core entries are filled, with the whole table: the one point where a wrap over every slot (the bindings&#x27; counting thunks and <code>query_end</code> hook) is in place before the handshake and the game assembly load call the table. <code>initialise()</code> refills the core slots each time, so the hook runs again on a runtime initialised again after <code>shutdown()</code>; a load or a hot reload refills nothing and does not run it. One target: binding another replaces it. A core slot the hook leaves <code>null</code> fails the table validation that follows (the runtime stays <code>DISABLED</code>).</td></tr>
<tr><td>public</td><td><code class="signature">on_<wbr>late_<wbr>writes</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::delegate</a>&lt;<span class="k">void</span>()&gt;</code></td><td><code class="signature">{}</code></td><td>Queue asynchronous loads of the final mirror values before audio and drawing.</td></tr>
<tr><td>public</td><td><code class="signature">on_reloaded</code></td><td><code class="signature"><a href="../../core/delegate/delegate-return-args.html">core::delegate</a>&lt;<span class="k">void</span>()&gt;</code></td><td><code class="signature">{}</code></td><td>Fires after a successful load or reload and after <code>unload_game_assembly</code> (editor refreshes inspectors).</td></tr>
<tr><td>public</td><td><code class="signature">QUERY_<wbr>SCOPE_<wbr>INLINE_<wbr>CHUNKS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">16</span></code></td><td>Chunk views a query scope holds without touching the heap: 10,000 rows of a 12-byte component are 13 chunks of 819 rows. A larger scope spills its state once per size step; finished states are reused best-fit, so the spilled one keeps serving the large scope.</td></tr>
<tr><td>public</td><td><code class="signature">QUERY_<wbr>SCOPE_<wbr>RESERVE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">4</span></code></td><td>Scope states (open and reusable) reserved up front: the nesting depth scripts realistically reach.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `active` {#function-active}

<div class="function-declaration" id="function-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="script-runtime.html">script_runtime</a> *active() <span class="k">noexcept</span>;</code></pre></div>

<p>The single runtime or <code>nullptr</code>. A loader running on a worker can only check presence. A queued load taken by the main thread uses the ordinary store, like a blocking load.</p>

#### `activity_tags` {#function-activity-tags}

<div class="function-declaration" id="function-activity-tags-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../ecs/component/component-id.html">ecs::component_id</a>&gt; activity_tags() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ids <code>set_activity_tags</code> kept (the valid ones, in the order given).</p>

#### `add_script` {#function-add-script}

<div class="function-declaration" id="function-add-script-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-entry-id.html">script_entry_id</a> add_script(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../core/types.html#symbol-u64">u64</a> classHash,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;fields,
    std::span&lt;<span class="k">const</span> std::string&gt; entityFields = {});</code></pre></div>

<p>Adds a <code><a href="../script-component/script-component.html">script_component</a></code> when missing, appends an entry with the given JSON fields (an object; invalid = defaults) and, in <code>PLAY</code> mode, queues its creation for the next flush. An invalid id when the entity is dead, the world detached or the entity already carries this class or <code>MAX_SCRIPTS_PER_ENTITY</code> scripts. A first script on a live entity while the world is locked is deferred: the set is made now and the <code><a href="../script-component/script-component.html">script_component</a></code> is recorded in <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code>, so the flush adds it and queues the creation; the returned id stays valid. An id <code><a href="#function-is-deferred-reserved-1">is_deferred_reserved</a>()</code> answers <code>true</code> for takes the script anyway: the entry is staged in a set of its own and the <code><a href="../script-component/script-component.html">script_component</a></code> is recorded in <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> behind the earlier commands on the id, so the flush places the entity with the set and queues the creation (a destroy or a removal of <code><a href="../script-component/script-component.html">script_component</a></code> recorded later drops the staged scripts, as it drops the component). The returned id names the entry in that set; when the entity already holds a <code><a href="../script-component/script-component.html">script_component</a></code> at the flush (a deferred instantiation root whose archive carries scripts), the staged entries are appended to its set instead and the id goes stale; entries that would take that set past <code>MAX_SCRIPTS_PER_ENTITY</code> are dropped at the flush with a <code>WARN</code>. A class already on the root wins over the staged script, with an ERROR. Known duplicates fail immediately, even in a query. <code>entityFields</code> names the top-level fields that hold entity references (<code>script_entry::entityFields</code>; stored sorted, without repeats and without empty names), so the entry&#x27;s references survive save and load while the class&#x27;s metadata is not loaded.</p>

<div class="function-declaration" id="function-add-script-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-entry-id.html">script_entry_id</a> add_script(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    std::string_view className,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;fields,
    std::span&lt;<span class="k">const</span> std::string&gt; entityFields = {});</code></pre></div>

<p>The same by the class&#x27;s full C# name, which the entry keeps (<code>script_entry::className</code>): its JSON form then names the class even while it is not loaded.</p>

#### `any_class_has` {#function-any-class-has}

<div class="function-declaration" id="function-any-class-has-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> any_class_has(
    <a href="../native-api.html#symbol-script-callback">script_callback</a> callback) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when a class of the loaded game assembly overrides the callback (the union of the callback masks, computed when an assembly load commits its classes); <code>false</code> without an assembly and for <code>COUNT</code>. The engine converts physics <code>STAY</code> contacts only while this answers <code>true</code> for <code>COLLISION_STAY</code>.</p>

#### `assembly_path` {#function-assembly-path}

<div class="function-declaration" id="function-assembly-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::filesystem::path &amp;assembly_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `asset_revision` {#function-asset-revision}

<div class="function-declaration" id="function-asset-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> asset_revision() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A change to the world sets, their authored fields or the available classes invalidates the engine&#x27;s list of asset owners. Reading or writing an archive alone does not adopt its scripts.</p>

#### `attach_registry` {#function-attach-registry}

<div class="function-declaration" id="function-attach-registry-1"><pre><code><span class="k">void</span> attach_registry(
    <a href="../../ecs/component-registry/component-registry.html">ecs::component_registry</a> *registry);</code></pre></div>

<p>The registry [EcsComponent] types register into (non-owning). Needed for <code>component_register_managed</code> and <code>component_lookup_type</code>; defaults to none.</p>

#### `attach_world` {#function-attach-world}

<div class="function-declaration" id="function-attach-world-1"><pre><code><span class="k">void</span> attach_world(
    <a href="../../ecs/world/world.html">ecs::world</a> *world);</code></pre></div>

<p>The world scripts act on (non-owning; <code>nullptr</code> detaches). Registers the <code><a href="../script-component/script-component.html">script_component</a></code> and activity tag observers on it and adopts the script sets its entities already carry (queuing their creates in <code>PLAY</code> mode); the owner must <code><a href="#function-destroy-all-1">destroy_all</a>()</code> before destroying the world. Swapping to another world destroys the live instances of the old one without OnDestroy (<code>WARN</code> when any exist): instances are bound to the ids of the world they were created on. The recorded activity changes are forgotten; instances that outlived a detach from the same world are checked against their entity&#x27;s tags again in <code>PLAY</code> mode.</p>

#### `backend` {#function-backend}

<div class="function-declaration" id="function-backend-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-host.html#symbol-script-backend">script_backend</a> backend() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The backend of the host: <code>NULL_HOST</code> also in an editor that found no .NET runtime, where scripts cannot run and only their components are kept.</p>

#### `begin_query_scope` {#function-begin-query-scope}

<div class="function-declaration" id="function-begin-query-scope-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; begin_query_scope(
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u32">u32</a>&gt; typeIds,
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u32">u32</a>&gt; withoutIds,
    <a href="../../core/types.html#symbol-u32">u32</a> writeMask,
    <a href="../native-api/conjure-query-scope.html">conjure_query_scope</a> &amp;out,
    <span class="k">bool</span> includeSwitchedOff = false);</code></pre></div>

<p>Opens a scope over the archetypes holding every type of <code>typeIds</code> (1..8) and none of <code>withoutIds</code> (0..8): locks the world, fills the chunk views (columns in <code>typeIds</code> order, <code>null</code> for an absent id) and bumps the change versions of the written columns. Required components must be on unless <code>includeSwitchedOff</code> is <code>true</code>. Exclusions test presence. Bit i of <code>writeMask</code> marks <code>typeIds</code>[i] as written; a column whose id no set bit names is only read and keeps its change version, so change filters downstream (transform propagation) skip it. An id repeated with and without its bit counts as written. <code>WRONG_THREAD</code>, <code>NOT_IN_PHASE</code>, <code>NOT_INITIALISED</code>, <code>INVALID_ARGUMENT</code> (no world, a bad or unregistered id in either list, a without id that is also in <code>typeIds</code>, a mask bit at or past the size of <code>typeIds</code>; id 0 is never valid). Allocation-free once warm: the <code><a href="../../ecs/query/query.html">ecs::query</a></code> is cached by required, excluded, and written ids and the <code>includeSwitchedOff</code> option (<code><a href="#function-cached-query-count-1">cached_query_count</a>()</code>) and finished scope states are reused, so the <code>scripting.update_10k_dod</code> gate of holds.</p>

<div class="function-declaration" id="function-begin-query-scope-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; begin_query_scope(
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u32">u32</a>&gt; typeIds,
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u32">u32</a>&gt; withoutIds,
    <a href="../native-api/conjure-query-scope.html">conjure_query_scope</a> &amp;out);</code></pre></div>

<p><code>begin_query_scope</code> with every column written (the bit of every id of <code>typeIds</code> set).</p>

<div class="function-declaration" id="function-begin-query-scope-3"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; begin_query_scope(
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u32">u32</a>&gt; typeIds,
    <a href="../native-api/conjure-query-scope.html">conjure_query_scope</a> &amp;out);</code></pre></div>

<p><code><a href="#function-begin-query-scope-1">begin_query_scope</a>(typeIds, {}, out)</code>: a scope that excludes nothing and writes every column.</p>

#### `cached_query_count` {#function-cached-query-count}

<div class="function-declaration" id="function-cached-query-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> cached_query_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Distinct queries <code>begin_query_scope</code> has cached, including the switch filter, since the world was attached.</p>

#### `classes` {#function-classes}

<div class="function-declaration" id="function-classes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../script-class-registry/script-class-registry.html">script_class_registry</a> &amp;classes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `classes_mutable` {#function-classes-mutable}

<div class="function-declaration" id="function-classes-mutable-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-class-registry/script-class-registry.html">script_class_registry</a> &amp;classes_mutable() <span class="k">noexcept</span>;</code></pre></div>

<p>The registry the native <code>script_register_class</code>/field entries fill (staging while a load runs).</p>

#### `clear_fixed_input` {#function-clear-fixed-input}

<div class="function-declaration" id="function-clear-fixed-input-1"><pre><code><span class="k">void</span> clear_fixed_input() <span class="k">noexcept</span>;</code></pre></div>

<p>Drop waiting transitions when simulation stops or the window loses focus. The frame snapshot stays available to Update.</p>

#### `clone_set_for_copy` {#function-clone-set-for-copy}

<div class="function-declaration" id="function-clone-set-for-copy-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> clone_set_for_copy(
    <a href="../../core/types.html#symbol-u32">u32</a> handle);</code></pre></div>

<p><code>ops.copy</code>: deep-copy a stored or parsed set for a new instance (owner unknown until <code>ADDED</code>).</p>

#### `collect_entry_fields` {#function-collect-entry-fields}

<div class="function-declaration" id="function-collect-entry-fields-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/json/document/json-document.html">core::json::document</a>&gt; collect_entry_fields(
    <a href="../script-component/script-entry-id.html">script_entry_id</a> id);</code></pre></div>

<p>The entry&#x27;s fields; for a live entry the JSON is refreshed from the instance first (unknown JSON keys preserved). <code>INSTANCE_NOT_FOUND</code>.</p>

#### `collect_fixed_input` {#function-collect-fixed-input}

<div class="function-declaration" id="function-collect-fixed-input-1"><pre><code><span class="k">void</span> collect_fixed_input() <span class="k">noexcept</span>;</code></pre></div>

<p>Add this frame&#x27;s routed button transitions to the next fixed script phase, once per frame after the input block is written. A press and release can both arrive before that step.</p>

#### `collision_source` {#function-collision-source}

<div class="function-declaration" id="function-collision-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::function&lt;std::span&lt;<span class="k">const</span> <a href="collision-event.html">collision_event</a>&gt;()&gt; &amp;collision_source() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The collision source set with <code><a href="#function-set-collision-source-1">set_collision_source</a>()</code>, or an empty function.</p>

#### `current_phase` {#function-current-phase}

<div class="function-declaration" id="function-current-phase-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../native-api.html#symbol-script-phase">script_phase</a> current_phase() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Phase being run, or <code>COUNT</code> outside a script phase (<code>query_begin</code> is refused with <code>NOT_IN_PHASE</code> then; the bindings entries check the thread only).</p>

#### `deferred_commands` {#function-deferred-commands}

<div class="function-declaration" id="function-deferred-commands-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../ecs/command-buffer/command-buffer.html">ecs::command_buffer</a> &amp;deferred_commands() <span class="k">noexcept</span>;</code></pre></div>

<p>The buffer bindings record structural requests into while <code>world::is_locked()</code>; flushed at <code>query_end</code> and at the phase-end force-close, when the world is not locked by anything else then. Valid while a world is attached. An id reserved here is passed to <code>note_deferred_reserved</code> / <code>note_deferred_instance</code> so later requests on it are recorded too.</p>

#### `deserialize_entity_scripts` {#function-deserialize-entity-scripts}

<div class="function-declaration" id="function-deserialize-entity-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; deserialize_entity_scripts(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;scripts);</code></pre></div>

<p>Replaces the entity&#x27;s scripts from the <code>serialize_entity_scripts</code> form. A live instance stays when the JSON has a &quot;created&quot; entry of its class for it (or any entry of it when its OnCreate threw): the fields whose values differ are written to it, a field the JSON leaves out gets the class default, and no callback runs, so its private state goes on (#473). Every other live instance is destroyed (OnDisable when active, then OnDestroy), and in <code>PLAY</code> mode an instance is queued for every other entry: one with &quot;created&quot; gets OnReload instead of OnCreate, one with &quot;started&quot; no OnStart; without them (older JSON) both run. The activity changes still pending take effect first, on the live instances. <code>INVALID_ARGUMENT</code> for malformed JSON, among it an &quot;<code>entityFields</code>&quot; that is present but not an array of non-empty strings (<code>null</code> included; an empty array marks nothing and is not written back). A &quot;class&quot; that does not fit the &quot;hash&quot; beside it is dropped: the hash decides.</p>

#### `destroy_all` {#function-destroy-all}

<div class="function-declaration" id="function-destroy-all-1"><pre><code><span class="k">void</span> destroy_all(
    <span class="k">bool</span> callOnDestroy);</code></pre></div>

<p>Destroys every live instance (when asked, OnDisable for an active one, then OnDestroy) and clears the pending queues and the recorded activity changes; entries keep their JSON with <code>INVALID_SLOT</code> and lose their <code>CREATED</code>, <code>STARTED</code>, <code>FAULTED</code> and <code>INACTIVE</code> flags.</p>

#### `destroy_entities` {#function-destroy-entities}

<div class="function-declaration" id="function-destroy-entities-1"><pre><code><span class="k">void</span> destroy_entities(
    std::span&lt;<span class="k">const</span> <a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; entities,
    <span class="k">bool</span> callOnDestroy);</code></pre></div>

<p><code>destroy_all</code> for the scripts of the given entities only (a scene about to unload while others stay): the live instances of every listed entity that is alive in the attached world are destroyed in one managed call (when asked, OnDisable for an active one, then OnDestroy, the entities still alive), their pending creates and recorded activity changes are dropped, and their entries keep their JSON with <code>INVALID_SLOT</code> and lose their <code>CREATED</code>, <code>STARTED</code>, <code>FAULTED</code> and <code>INACTIVE</code> flags. The entities stay alive (the caller destroys them), and the instances, pending creates and recorded changes of every other entity are untouched, as are the instances already detached for a deferred OnDestroy and the destroys <code>Entity.Destroy</code> queued. Dead, unscripted and repeated entities are ignored; an empty span does nothing.</p>

#### `dispatch_collision_events` {#function-dispatch-collision-events}

<div class="function-declaration" id="function-dispatch-collision-events-1"><pre><code><span class="k">void</span> dispatch_collision_events(
    std::span&lt;<span class="k">const</span> <a href="collision-event.html">collision_event</a>&gt; events);</code></pre></div>

<p>Runs as the <code>FIXED_UPDATE</code> phase: the recorded activity changes take effect first (<code>set_activity_tags</code>), then one <code><a href="../native-api/conjure-collision-record.html">conjure_collision_record</a></code> is built per participating live, active entry whose class overrides the callback of the event&#x27;s kind (<code>COLLISION_STAY</code> included) and they go out in one <code>dispatch_collisions</code> call. The record buffer is kept between calls, so a warm dispatch allocates nothing.</p>

#### `dispatch_ui_events` {#function-dispatch-ui-events}

<div class="function-declaration" id="function-dispatch-ui-events-1"><pre><code><span class="k">void</span> dispatch_ui_events();</code></pre></div>

<p>Runs as <code>scripting.ui_dispatch</code>, in <code>UPDATE</code> before <code>scripting.update</code>: takes the installed source&#x27;s batch and, when it holds records, makes one <code>dispatch_ui_events</code> call inside the <code>UPDATE</code> phase (the recorded activity changes take effect first, the handlers&#x27; open query scopes are force-closed and the deferred commands flushed afterwards) and reports the statuses back (<code>ui_event_source::ui_events_dispatched</code>). A runtime that is not ready makes no managed call and reports <code>NOT_INITIALISED</code>. No source, or an empty batch, does nothing. Allocates nothing.</p>

#### `end_query_scope` {#function-end-query-scope}

<div class="function-declaration" id="function-end-query-scope-1"><pre><code><span class="k">void</span> end_query_scope(
    <a href="../../core/types.html#symbol-u32">u32</a> scopeId);</code></pre></div>

<p>Closes a scope (unknown ids are ignored with a <code>DEBUG</code> log) and flushes <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> once no scope stays open.</p>

#### `entity_name` {#function-entity-name}

<div class="function-declaration" id="function-entity-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view entity_name(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The name of a live entity, or &quot;&quot;: from the name source when it keeps the attached world&#x27;s names, otherwise from the runtime&#x27;s table.</p>

#### `entity_name_count` {#function-entity-name-count}

<div class="function-declaration" id="function-entity-name-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> entity_name_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Entities with a name in the runtime&#x27;s own table (diagnostics and tests); names kept by the name source are not counted.</p>

#### `entry` {#function-entry}

<div class="function-declaration" id="function-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../script-component/script-entry.html">script_entry</a> *entry(
    <a href="../script-component/script-entry-id.html">script_entry_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The entry behind an id, or <code>nullptr</code>.</p>

#### `entry_of_slot` {#function-entry-of-slot}

<div class="function-declaration" id="function-entry-of-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-entry-id.html">script_entry_id</a> entry_of_slot(
    <a href="../../core/types.html#symbol-i32">i32</a> slot) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The entry a managed slot belongs to, or an invalid id.</p>

#### `find_entity_by_name` {#function-find-entity-by-name}

<div class="function-declaration" id="function-find-entity-by-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../ecs/entity/entity.html">ecs::entity</a> find_entity_by_name(
    std::string_view name) <span class="k">const</span>;</code></pre></div>

<p>A live entity named <code>name</code>, or <code>NULL_ENTITY</code> (&quot;&quot; finds nothing): the name source&#x27;s find when it keeps the attached world&#x27;s names, otherwise the first live entity of the runtime&#x27;s table (in no particular order).</p>

#### `flush_pending` {#function-flush-pending}

<div class="function-declaration" id="function-flush-pending-1"><pre><code><span class="k">void</span> flush_pending();</code></pre></div>

<p>Processes the pending destroys (OnDisable for an active instance, then OnDestroy, then entity destruction), the creates (one <code>create_instances</code> call: OnCreate, or OnReload for an entry a hot reload recreates, each with <code>CREATE_FLAG_INACTIVE</code> when its entity is inactive) and the recorded activity changes (<code>set_activity_tags</code>) until all three are empty or <code>MAX_FLUSH_ITERATIONS</code> passed.</p>

#### `flush_saved_data` {#function-flush-saved-data}

<div class="function-declaration" id="function-flush-saved-data-1"><pre><code><span class="k">void</span> flush_saved_data(
    <span class="k">bool</span> force);</code></pre></div>

<p>Give the SDK a chance to commit dirty game settings. At frame end the SDK rate-limits writes. A scene transition or end of Play forces a write even within that interval.</p>

#### `frame_block` {#function-frame-block}

<div class="function-declaration" id="function-frame-block-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../native-api/conjure-frame-block.html">conjure_frame_block</a> &amp;frame_block() <span class="k">noexcept</span>;</code></pre></div>

#### `free_set_from_destruct` {#function-free-set-from-destruct}

<div class="function-declaration" id="function-free-set-from-destruct-1"><pre><code><span class="k">void</span> free_set_from_destruct(
    <a href="../../core/types.html#symbol-u32">u32</a> handle);</code></pre></div>

<p><code>ops.destruct</code>: frees the set; live slots are detached and their OnDestroy (after OnDisable for an active instance) deferred.</p>

#### `has_script` {#function-has-script}

<div class="function-declaration" id="function-has-script-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_script(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../core/types.html#symbol-u64">u64</a> classHash) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True if adding this exact class would duplicate a known script, including deferred requests. A reserved prefab&#x27;s own scripts become known at flush.</p>

#### `host` {#function-host}

<div class="function-declaration" id="function-host-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-host/script-host.html">script_host</a> &amp;host() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-host-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../script-host/script-host.html">script_host</a> &amp;host() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `initialise` {#function-initialise}

<div class="function-declaration" id="function-initialise-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; initialise(
    <span class="k">const</span> <a href="script-runtime-config.html">script_runtime_config</a> &amp;config);</code></pre></div>

<p>Bindings must have filled <code><a href="#function-native-api-1">native_api</a>()</code> before this call; the core entries are filled here, and then <code>on_core_entries_filled</code> runs over the complete table, before the table is validated, before the host&#x27;s handshake and before any game assembly loads (so a wrap it installs sees every call the load makes). Initialises the host and loads <code>config.gameAssemblyPath</code> when set. A host start or table validation failure leaves the runtime <code>DISABLED</code>: entries keep their JSON with <code>INVALID_SLOT</code> and every phase is a no-op. A failure to load <code>config.gameAssemblyPath</code> is returned (<code>ASSEMBLY_LOAD_FAILED</code>) but leaves the runtime <code>READY</code> without an assembly (scenes still load); call <code>load_game_assembly</code> again once it is built.</p>

#### `is_assembly_loaded` {#function-is-assembly-loaded}

<div class="function-declaration" id="function-is-assembly-loaded-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_assembly_loaded() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_deferred_instance` {#function-is-deferred-instance}

<div class="function-declaration" id="function-is-deferred-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_deferred_instance(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for a root <code>note_deferred_instance</code> remembered that no flush has applied yet. Such a root takes component, script and destroy requests like any reserved id; <code>record_reserved_remove</code> cannot tell what its archive holds, so it always records for it.</p>

#### `is_deferred_reserved` {#function-is-deferred-reserved}

<div class="function-declaration" id="function-is-deferred-reserved-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_deferred_reserved(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for an id <code>note_deferred_reserved</code> or <code>note_deferred_instance</code> remembered that no flush of <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> has applied yet (the world&#x27;s <code>is_alive</code> answers <code>false</code> for it).</p>

#### `is_entity_active` {#function-is-entity-active}

<div class="function-declaration" id="function-is-entity-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_entity_active(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the entity is alive in the attached world and carries none of the activity tags; <code>false</code> without a world and for a dead entity.</p>

#### `is_slot_enabled` {#function-is-slot-enabled}

<div class="function-declaration" id="function-is-slot-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_slot_enabled(
    <a href="../../core/types.html#symbol-i32">i32</a> slot) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Reads the script&#x27;s own switch immediately, even during creation. False for an unknown slot.</p>

#### `load_game_assembly` {#function-load-game-assembly}

<div class="function-declaration" id="function-load-game-assembly-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_game_assembly(
    <span class="k">const</span> std::filesystem::path &amp;assemblyPath);</code></pre></div>

<p>Loads the game assembly: new load context, classes staged then committed, every entry whose class now exists is created in <code>PLAY</code> mode. With an assembly already loaded this is a reload. <code>NOT_INITIALISED</code>, <code>ASSEMBLY_LOAD_FAILED</code>, or <code>NOT_SUPPORTED</code> once a gated run&#x27;s startup has ended (<code>core::runtime_loading</code>: a Distribution game loads no managed code after startup); nothing changes.</p>

#### `mark_faulted` {#function-mark-faulted}

<div class="function-declaration" id="function-mark-faulted-1"><pre><code><span class="k">void</span> mark_faulted(
    <a href="../../core/types.html#symbol-i32">i32</a> slot,
    <a href="../native-api.html#symbol-script-callback">script_callback</a> callback);</code></pre></div>

<p><code>script_mark_faulted</code>: records the <code>FAULTED</code> flag on the entry of a slot with a <code>WARN</code> (an OnCreate or OnReload fault disables every callback of the instance, any other callback is disabled after three consecutive faults). A fault reported inside <code>create_instances</code>, before the slot is mapped, is applied and logged once the slot is.</p>

#### `mode` {#function-mode}

<div class="function-declaration" id="function-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-runtime.html#symbol-script-mode">script_mode</a> mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `name_source` {#function-name-source}

<div class="function-declaration" id="function-name-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="entity-name-source.html">entity_name_source</a> *name_source() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The installed name source, or <code>nullptr</code>.</p>

#### `native_api` {#function-native-api}

<div class="function-declaration" id="function-native-api-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../native-api/conjure-native-api.html">conjure_native_api</a> &amp;native_api() <span class="k">noexcept</span>;</code></pre></div>

#### `note_component_write` {#function-note-component-write}

<div class="function-declaration" id="function-note-component-write-1"><pre><code><span class="k">void</span> note_component_write(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> owner,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id);</code></pre></div>

<p>Track the written owner. Read back its final values only after the query flush.</p>

#### `note_deferred_instance` {#function-note-deferred-instance}

<div class="function-declaration" id="function-note-deferred-instance-1"><pre><code><span class="k">void</span> note_deferred_instance(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> root);</code></pre></div>

<p>Remembers the root <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code>.<code>instantiate()</code> returned, until the flush. Its archive gives it components the runtime does not see, so <code>record_reserved_remove</code> always records for it. A <code>null</code> id is ignored.</p>

#### `note_deferred_reserved` {#function-note-deferred-reserved}

<div class="function-declaration" id="function-note-deferred-reserved-1"><pre><code><span class="k">void</span> note_deferred_reserved(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    std::span&lt;<span class="k">const</span> <a href="../../ecs/component/component-id.html">ecs::component_id</a>&gt; recorded = {});</code></pre></div>

<p>Remembers an id <code>create_entity()</code> of <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> reserved, until the flush that makes it alive or releases it. <code>recorded</code> are the components the caller already added to it in the buffer. A <code>null</code> id is ignored; noting an id twice adds the components to the first note.</p>

#### `note_mirror_mismatch` {#function-note-mirror-mismatch}

<div class="function-declaration" id="function-note-mirror-mismatch-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> note_mirror_mismatch(
    <a href="../../core/types.html#symbol-u64">u64</a> nameHash);</code></pre></div>

<p><code>component_lookup_type</code>: <code>true</code> the first time a mirror name mismatches since the last assembly load, shutdown or world attach (the caller logs it then); <code>false</code> after that.</p>

#### `on_component_added` {#function-on-component-added}

<div class="function-declaration" id="function-on-component-added-1"><pre><code><span class="k">void</span> on_component_added(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../script-component/script-component.html">script_component</a> &amp;component);</code></pre></div>

<p>Called by the <code>ADDED</code> observer: adopts the set (owner = entity; for a zero handle the scripts <code>add_script</code> staged on a reserved id, or else an empty set) and queues creates in <code>PLAY</code> mode.</p>

#### `on_component_removed` {#function-on-component-removed}

<div class="function-declaration" id="function-on-component-removed-1"><pre><code><span class="k">void</span> on_component_removed(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <span class="k">const</span> <a href="../script-component/script-component.html">script_component</a> &amp;component);</code></pre></div>

<p>Called by the <code>REMOVED</code> observer on <code><a href="../script-component/script-component.html">script_component</a></code> (and by <code>ops.destruct</code> for sets freed with live instances): detaches the set&#x27;s slots and defers their OnDestroy (after OnDisable for an active instance) to the next flush.</p>

#### `open_query_scope_count` {#function-open-query-scope-count}

<div class="function-declaration" id="function-open-query-scope-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> open_query_scope_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `play_stop_requested` {#function-play-stop-requested}

<div class="function-declaration" id="function-play-stop-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> play_stop_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the current Play session requested Stop.</p>

#### `read_set_json` {#function-read-set-json}

<div class="function-declaration" id="function-read-set-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; read_set_json(
    <a href="../../core/types.html#symbol-u32">u32</a> handle,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;in);</code></pre></div>

<p><code>serializer.readJson</code>: replaces the entries of a set from the {&quot;scripts&quot;:[...]} object (&quot;started&quot; and &quot;created&quot; restore their flags, &quot;<code>entityFields</code>&quot; the marked fields, and live instances stay or go as in <code>deserialize_entity_scripts</code>); creates the set when <code>handle</code> is <code>INVALID_SET_HANDLE</code> and returns the handle to store. <code>INVALID_ARGUMENT</code>, the set untouched, for malformed JSON, among it an &quot;<code>entityFields</code>&quot; that is present but not an array of non-empty strings (<code>null</code> included; an empty array marks nothing).</p>

#### `record_locked_add` {#function-record-locked-add}

<div class="function-declaration" id="function-record-locked-add-1"><pre><code><span class="k">void</span> record_locked_add(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id,
    std::span&lt;<span class="k">const</span> std::byte&gt; payload);</code></pre></div>

<p>Records an add on a live entity in a locked world. A switch in this scope can target that addition.</p>

#### `record_locked_script_remove` {#function-record-locked-script-remove}

<div class="function-declaration" id="function-record-locked-script-remove-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> record_locked_script_remove(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p>Remove the script component during a query. A following add starts a new set.</p>

#### `record_reserved_add` {#function-record-reserved-add}

<div class="function-declaration" id="function-record-reserved-add-1"><pre><code><span class="k">bool</span> record_reserved_add(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id,
    std::span&lt;<span class="k">const</span> std::byte&gt; payload);</code></pre></div>

<p><code>component_add</code> on a reserved id: records <code>add_raw</code> in <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> and returns <code>true</code>; <code>false</code> (nothing recorded) for any other id or an unregistered component id. At the flush a second add of a component with a value overwrites the first, as a set would; an add without a payload gives the default value only when no earlier add on the id carried one, and otherwise keeps that value.</p>

#### `record_reserved_remove` {#function-record-reserved-remove}

<div class="function-declaration" id="function-record-reserved-remove-1"><pre><code><span class="k">bool</span> record_reserved_remove(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id);</code></pre></div>

<p><code>component_remove</code> on a reserved id: records <code>remove_raw</code> in <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> (cancelling the earlier adds and sets of the component on it) and returns <code>true</code> when the commands recorded so far give it the component, and always for an instantiation root. False, with nothing recorded, when there is nothing to remove, for any other id and for an unregistered component id. Removing <code><a href="../script-component/script-component.html">script_component</a></code> also drops the scripts <code>add_script</code> staged on the id.</p>

#### `record_reserved_set` {#function-record-reserved-set}

<div class="function-declaration" id="function-record-reserved-set-1"><pre><code><span class="k">bool</span> record_reserved_set(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id,
    std::span&lt;<span class="k">const</span> std::byte&gt; payload);</code></pre></div>

<p><code>component_set</code> on a reserved id: records <code>set_raw</code> in <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> and returns <code>true</code>; <code>false</code> for any other id or an unregistered component id. A set the flush finds no component for (no add of the component on the id is left at the flush: none was recorded, or a later remove took it) is skipped and counted in the flush&#x27;s <code>DEBUG</code> line. A tag has no value to write: nothing is recorded and the call still returns <code>true</code>.</p>

#### `registry` {#function-registry}

<div class="function-declaration" id="function-registry-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../ecs/component-registry/component-registry.html">ecs::component_registry</a> *registry() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `reload_game_assembly` {#function-reload-game-assembly}

<div class="function-declaration" id="function-reload-game-assembly-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; reload_game_assembly(
    <span class="k">const</span> std::filesystem::path &amp;assemblyPath);</code></pre></div>

<p>Hot reload: load new -&gt; collect fields -&gt; destroy -&gt; unload -&gt; swap registries -&gt; recreate. OnCreate runs once per entity lifetime: an entry whose OnCreate returned (the <code>CREATED</code> flag) is recreated with <code>CREATE_FLAG_ALREADY_CREATED</code> and runs OnReload after its fields are restored, an entry whose create was still queued, or whose OnCreate threw, runs OnCreate, and OnStart does not run again (an entry whose OnCreate threw never attempted it: it runs after that OnCreate). The destroys and activity changes still pending take effect first, on the old instances (OnDestroy, OnDisable, OnEnable); a recreated instance then starts in its entity&#x27;s state (<code>CREATE_FLAG_INACTIVE</code>). A failed load leaves the running game untouched; a leaked load context is a <code>WARN</code> (<code>ASSEMBLY_LEAKED</code> is logged, not returned). A Distribution game has no hot reload: once its startup has ended this is <code>NOT_SUPPORTED</code>, as for <code>load_game_assembly</code>, and nothing changes.</p>

#### `remap_entity_fields` {#function-remap-entity-fields}

<div class="function-declaration" id="function-remap-entity-fields-1"><pre><code><span class="k">void</span> remap_entity_fields(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <span class="k">const</span> std::function&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>(ecs::entity)&gt; &amp;remap);</code></pre></div>

<p>Rewrites every <code>ENTITY</code> field (and <code>LIST</code> of <code>ENTITY</code>) of the entity&#x27;s scripts through <code>remap</code> using the class schema, and every marked entity field the schema does not describe (all of them while the class is not loaded), then re-applies the fields when live.</p>

#### `remap_set_entities` {#function-remap-set-entities}

<div class="function-declaration" id="function-remap-set-entities-1"><pre><code><span class="k">void</span> remap_set_entities(
    <a href="../../core/types.html#symbol-u32">u32</a> handle,
    <span class="k">const</span> <a href="../../ecs/entity/entity-remap.html">ecs::entity_remap</a> &amp;map);</code></pre></div>

<p><code>serializer.remapEntities</code>: archive-local references become real through <code>map</code>; real references that are targets of <code>map</code> become archive-local (so the same hook serves capture and instantiation). The references are the <code>ENTITY</code> fields of the class schema, and among the fields it does not describe (all of them while the class is not loaded) the marked ones and those that hold archive-local references (<code>find_archive_references</code>), which are marked from then on.</p>

#### `remove_script` {#function-remove-script}

<div class="function-declaration" id="function-remove-script-1"><pre><code><span class="k">void</span> remove_script(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../script-component/script-entry-id.html">script_entry_id</a> id);</code></pre></div>

<p>Destroys the entry&#x27;s instance now (OnDisable when it is active, then OnDestroy, entity alive) and removes the entry. Ignored (<code>DEBUG</code> log) when the id does not belong to the entity&#x27;s script set or no world is attached.</p>

#### `request_entity_destroy` {#function-request-entity-destroy}

<div class="function-declaration" id="function-request-entity-destroy-1"><pre><code><span class="k">void</span> request_entity_destroy(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p><code>Entity.Destroy()</code> from C#: an entity with live scripts is destroyed at the next flush, after OnDestroy (preceded by OnDisable for an active instance) ran with the entity alive (even when requested inside a query scope); one without is destroyed now, or through <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code> while the world is locked. An id <code><a href="#function-is-deferred-reserved-1">is_deferred_reserved</a>()</code> answers <code>true</code> for (it has no instance yet) records the destroy in <code><a href="#function-deferred-commands-1">deferred_commands</a>()</code>, where it wins over every command on the id: the id never becomes alive. On a root <code><a href="#function-is-deferred-instance-1">is_deferred_instance</a>()</code> answers <code>true</code> for, the flush cancels the whole copy, so the archive&#x27;s inner entities never become alive either. Anything else that is not alive is ignored.</p>

#### `request_play_stop` {#function-request-play-stop}

<div class="function-declaration" id="function-request-play-stop-1"><pre><code><span class="k">void</span> request_play_stop() <span class="k">noexcept</span>;</code></pre></div>

<p>Ask the editor to leave the current Play after returning from managed code. Additional requests in this session coalesce and Stop clears the request.</p>

#### `run_phase` {#function-run-phase}

<div class="function-declaration" id="function-run-phase-1"><pre><code><span class="k">void</span> run_phase(
    <a href="../native-api.html#symbol-script-phase">script_phase</a> phase,
    <a href="../../core/types.html#symbol-f32">f32</a> deltaTime);</code></pre></div>

<p>The recorded activity changes take effect first (<code>set_activity_tags</code>; their OnDisable and OnEnable run in the phase), then one managed call for the phase, then the open query scopes are force-closed (<code>WARN</code>), the deferred commands flushed and <code><a href="#function-flush-pending-1">flush_pending</a>()</code> run while the phase is still current (so OnCreate/OnDestroy of that flush may open query scopes). Outside <code>run_phase</code> and <code>dispatch_collision_events</code> (<code>FIXED_UPDATE</code>) a query scope is refused with <code>NOT_IN_PHASE</code>: the flushes of <code>frame_begin</code>, <code>frame_end</code> and <code>set_mode</code> run no phase.</p>

#### `runs_game_code` {#function-runs-game-code}

<div class="function-declaration" id="function-runs-game-code-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> runs_game_code() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a callback of the game&#x27;s scripts runs, whoever caused it (a phase, a flush, a change of the mode, a hot reload), and while what they asked for is carried out. What changes in the world meanwhile is the game&#x27;s doing: the editor tells it from its own edits by this.</p>

#### `sample_managed_memory` {#function-sample-managed-memory}

<div class="function-declaration" id="function-sample-managed-memory-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="managed-memory-delta.html">managed_memory_delta</a> sample_managed_memory();</code></pre></div>

<p>Samples the managed heap through <code>conjure_managed_api::sample_memory</code> (the engine calls it once per frame, at step 15 of, on the main thread) and returns what changed since the previous sample. Every field is 0 without a ready host or when the sample fails, and the next sample then starts over. The first sample after initialise, and a sample whose cumulative counters went down (the managed runtime restarted), report the heap size and 0 for the rest.</p>

#### `script_component_id` {#function-script-component-id}

<div class="function-declaration" id="function-script-component-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../ecs/component/component-id.html">ecs::component_id</a> script_component_id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `scripts_of` {#function-scripts-of}

<div class="function-declaration" id="function-scripts-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../script-component/script-entry-id.html">script_entry_id</a>&gt; scripts_of(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">const</span>;</code></pre></div>

<p>Every entry id of the entity in set order (empty without scripts).</p>

#### `serialize_entity_scripts` {#function-serialize-entity-scripts}

<div class="function-declaration" id="function-serialize-entity-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/json/document/json-document.html">core::json::document</a>&gt; serialize_entity_scripts(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p>{&quot;scripts&quot;:[{&quot;class&quot;,&quot;hash&quot;,&quot;fields&quot;}]} of the entity&#x27;s set (live fields refreshed first), each entry with &quot;started&quot;: <code>true</code> and &quot;created&quot;: <code>true</code> when its <code>STARTED</code> and <code>CREATED</code> flags are set and with &quot;<code>entityFields</code>&quot;, the sorted names of the top-level fields with entity references that its loaded class does not describe or that hold a real id (not <code>null</code>, not archive-local), when there are any: such a text stays right when it is read back after a reload took the class away. &quot;class&quot; is the loaded class&#x27;s name, else the one the entry keeps, &quot;&quot; when neither is known; {&quot;scripts&quot;:[]} for an entity without scripts. <code>ENTITY_NOT_ALIVE</code> through the ecs category.</p>

#### `set_activity_tags` {#function-set-activity-tags}

<div class="function-declaration" id="function-set-activity-tags-1"><pre><code><span class="k">void</span> set_activity_tags(
    std::span&lt;<span class="k">const</span> <a href="../../ecs/component/component-id.html">ecs::component_id</a>&gt; tags);</code></pre></div>

<p>The component ids that make an entity inactive (the engine passes <code>scene.disabled</code> and <code>scene.inactive</code>, so this module needs no scene code): an instance is active while its entity is alive and carries none of them. Invalid ids are ignored; an empty span (the default) makes every instance active. The runtime observes <code>ADDED</code> and <code>REMOVED</code> of each tag on the attached world (again after <code>attach_world</code>) and records the entity only in <code>PLAY</code> mode, with a ready host, when it carries a <code><a href="../script-component/script-component.html">script_component</a></code>: nothing is recorded in <code>EDIT</code> mode, and <code>set_mode</code> and <code>attach_world</code> forget what was recorded, because a <code>PLAY</code> session creates every instance from its entity&#x27;s current tags (<code>CREATE_FLAG_INACTIVE</code>). A recorded change takes effect where a Destroy does, at the first of: a <code>flush_pending</code> (the end of the phase that made it; for a change made outside a phase, also the flushes of <code>frame_begin</code>, <code>frame_end</code> and <code>set_mode</code>, which run no phase, so a query scope OnEnable or OnDisable opens there is refused with <code>NOT_IN_PHASE</code>), the start of the next <code>run_phase</code>, the start of <code>dispatch_collision_events</code>, and before a hot reload or a set replace (<code>deserialize_entity_scripts</code>, <code>read_set_json</code>) touches live instances. There the instances whose state differs get one <code>conjure_managed_api::set_active</code> call for those that became inactive (OnDisable), then one for those that became active (OnEnable, then OnStart before the next <code>FIXED_UPDATE</code> or <code>UPDATE</code> when it never ran); a change undone before that point calls nothing. An inactive instance joins no phase, gets no collision records and is not marked started. Changing the tags in <code>PLAY</code> mode re-checks every entity with live scripts at the next of those points.</p>

#### `set_collision_source` {#function-set-collision-source}

<div class="function-declaration" id="function-set-collision-source-1"><pre><code><span class="k">void</span> set_collision_source(
    std::function&lt;std::span&lt;<span class="k">const</span> <a href="collision-event.html">collision_event</a>&gt;()&gt; source);</code></pre></div>

<p>The source <code>scripting.collision_dispatch</code> reads (the engine binds <code>physics_world::contact_events</code>).</p>

#### `set_component_enabled` {#function-set-component-enabled}

<div class="function-declaration" id="function-set-component-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> set_component_enabled(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id,
    <span class="k">bool</span> enabled);</code></pre></div>

<p>Sets a held component&#x27;s own switch, recording the change during a query. False for a dead entity, an unknown or unswitchable type, or a missing component. A reserved prefab&#x27;s contents resolve at flush.</p>

#### `set_entity_name` {#function-set-entity-name}

<div class="function-declaration" id="function-set-entity-name-1"><pre><code><span class="k">void</span> set_entity_name(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    std::string_view name);</code></pre></div>

<p>Names an entity (empty erases). Through the name source when it keeps the attached world&#x27;s names (<code>entity_name_source::assign</code>), otherwise in the runtime&#x27;s table, where the name lives until the entity is destroyed, by any path (an observer of the attached world), or the world is detached. Without a world nothing happens.</p>

#### `set_entity_name_source` {#function-set-entity-name-source}

<div class="function-declaration" id="function-set-entity-name-source-1"><pre><code><span class="k">void</span> set_entity_name_source(
    <a href="entity-name-source.html">entity_name_source</a> *source) <span class="k">noexcept</span>;</code></pre></div>

<p>The source the name calls below go to while its <code>keeps_names_of</code> answers <code>true</code> for the attached world (non-owning; <code>nullptr</code>, the default, uninstalls it). The caller keeps it alive while it is installed.</p>

#### `set_entry_enabled` {#function-set-entry-enabled}

<div class="function-declaration" id="function-set-entry-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_entry_enabled(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../../core/types.html#symbol-u32">u32</a> index,
    <span class="k">bool</span> enabled);</code></pre></div>

<p>Sets one script&#x27;s own saved switch. Updates and callbacks observe it at the next activity point.</p>

#### `set_field` {#function-set-field}

<div class="function-declaration" id="function-set-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_field(
    <a href="../script-component/script-entry-id.html">script_entry_id</a> id,
    <a href="../../core/types.html#symbol-u64">u64</a> fieldHash,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;value);</code></pre></div>

<p>Rewrites one field&#x27;s JSON; in <code>PLAY</code> mode also applies it to the live instance as a single-field blob. <code>INSTANCE_NOT_FOUND</code>, <code>CLASS_NOT_FOUND</code>, <code>FIELD_NOT_FOUND</code>, <code>INVALID_ARGUMENT</code> (type mismatch).</p>

#### `set_load_check` {#function-set-load-check}

<div class="function-declaration" id="function-set-load-check-1"><pre><code><span class="k">void</span> set_load_check(
    std::function&lt;<a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;(<span class="k">const</span> std::filesystem::path &amp;)&gt; check);</code></pre></div>

<p>Asked with the path before each load and reload; an error refuses it, is returned as it is and changes nothing. The editor loads only the current build of its project&#x27;s scripts this way. An empty function, the default, lets every assembly load.</p>

#### `set_mode` {#function-set-mode}

<div class="function-declaration" id="function-set-mode-1"><pre><code><span class="k">void</span> set_mode(
    <a href="../script-runtime.html#symbol-script-mode">script_mode</a> mode);</code></pre></div>

<p><code>EDIT</code> -&gt; <code>PLAY</code> creates every instance of the attached world&#x27;s entities (and flushes), the instances of an inactive entity with <code>CREATE_FLAG_INACTIVE</code>; <code>PLAY</code> -&gt; <code>EDIT</code> destroys them (OnDisable for an active one, then OnDestroy) and clears their <code>CREATED</code>, <code>STARTED</code>, <code>FAULTED</code> and <code>INACTIVE</code> flags, so the next <code>PLAY</code> runs OnCreate and OnStart again (the created and started flags are for hot reload only). Both forget the recorded activity changes.</p>

#### `set_slot_enabled` {#function-set-slot-enabled}

<div class="function-declaration" id="function-set-slot-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_slot_enabled(
    <a href="../../core/types.html#symbol-i32">i32</a> slot,
    <span class="k">bool</span> enabled);</code></pre></div>

<p>Changes a script&#x27;s own switch from its managed instance, including inside OnCreate and OnReload.</p>

#### `set_time_scale_source` {#function-set-time-scale-source}

<div class="function-declaration" id="function-set-time-scale-source-1"><pre><code><span class="k">void</span> set_time_scale_source(
    std::function&lt;<a href="../../core/types.html#symbol-f32">f32</a>()&gt; source);</code></pre></div>

<p>The scale the next frame runs at (the engine binds the application&#x27;s pending time scale): it is copied into the frame block&#x27;s <code>pending_time_scale</code> at the start of <code>flush_pending</code>, <code>run_phase</code>, <code>dispatch_collision_events</code> and <code>dispatch_ui_events</code> (the OnDisable and OnDestroy that <code>destroy_all</code> and a reload run read the field as written last), so a script created by the editor&#x27;s Play reads the scale its session starts at even when a Stop and a Play share one frame. An empty function (the default) leaves the field as it was written last.</p>

#### `set_ui_event_source` {#function-set-ui-event-source}

<div class="function-declaration" id="function-set-ui-event-source-1"><pre><code><span class="k">void</span> set_ui_event_source(
    <a href="ui-event-source.html">ui_event_source</a> *source) <span class="k">noexcept</span>;</code></pre></div>

<p>The source <code>scripting.ui_dispatch</code> reads (non-owning; <code>nullptr</code>, the default, uninstalls it): the engine installs the game UI&#x27;s event queue. The caller keeps it alive while it is installed, and does not install or uninstall a source from inside that source&#x27;s own dispatch.</p>

#### `shutdown` {#function-shutdown}

<div class="function-declaration" id="function-shutdown-1"><pre><code><span class="k">void</span> shutdown();</code></pre></div>

<p><code><a href="#function-destroy-all-1">destroy_all</a>(true)</code>, unload, host shutdown. The runtime may be initialised again.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="script-runtime-stats.html">script_runtime_stats</a> stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `status` {#function-status}

<div class="function-declaration" id="function-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-host.html#symbol-script-host-status">script_host_status</a> status() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `store` {#function-store}

<div class="function-declaration" id="function-store-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-store.html">script_store</a> &amp;store() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-store-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../script-component/script-store.html">script_store</a> &amp;store() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `unload_game_assembly` {#function-unload-game-assembly}

<div class="function-declaration" id="function-unload-game-assembly-1"><pre><code><span class="k">void</span> unload_game_assembly();</code></pre></div>

<p>Takes the game assembly away as a reload with an assembly without classes would: the instances are destroyed without OnDestroy, every entry keeps its fields, and no class is known until the next load. Nothing happens without an assembly.</p>

#### `update_asset_fields` {#function-update-asset-fields}

<div class="function-declaration" id="function-update-asset-fields-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> update_asset_fields(
    <a href="../../core/types.html#symbol-i32">i32</a> slot,
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u64">u64</a>&gt; fields,
    std::span&lt;<span class="k">const</span> <a href="../native-api/conjure-uuid.html">conjure_uuid</a>&gt; ids);</code></pre></div>

<p>Publish a live slot&#x27;s typed asset ids without rewriting the saved scene fields.</p>

#### `visit_asset_fields` {#function-visit-asset-fields}

<div class="function-declaration" id="function-visit-asset-fields-1"><pre><code><span class="k">void</span> visit_asset_fields(
    <a href="../../core/types.html#symbol-u32">u32</a> handle,
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(<span class="k">const</span> <a href="../script-class-registry/script-class-info.html">script_class_info</a> &amp;, <span class="k">const</span> <a href="../script-class-registry/script-field-info.html">script_field_info</a> &amp;, core::uuid)&gt; &amp;visit,
    <span class="k">bool</span> creatingOnly = false) <span class="k">const</span>;</code></pre></div>

<p>Visits the typed asset ids in a stored or loader-parsed set, including lists and code defaults. Main thread. No managed callbacks. The class and field belong to the current assembly.</p>

#### `world` {#function-world}

<div class="function-declaration" id="function-world-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../ecs/world/world.html">ecs::world</a> *world() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `write_set_json` {#function-write-set-json}

<div class="function-declaration" id="function-write-set-json-1"><pre><code><span class="k">void</span> write_set_json(
    <a href="../../core/types.html#symbol-u32">u32</a> handle,
    <a href="../../core/json/writer/json-writer.html">core::json::writer</a> &amp;out);</code></pre></div>

<p><code>serializer.writeJson</code>: the {&quot;scripts&quot;:[...]} object of a set (live fields refreshed first; the <code>serialize_entity_scripts</code> form, &quot;started&quot;, &quot;created&quot; and &quot;<code>entityFields</code>&quot; included). An importer may write a parsed set on a worker while the main thread waits and the registry is stable.</p>

### Private

#### `add_entry` {#function-add-entry}

<div class="function-declaration" id="function-add-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-entry-id.html">script_entry_id</a> add_entry(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="../script-component/script-entry.html">script_entry</a> entryValue);</code></pre></div>

#### `adopt_world_sets` {#function-adopt-world-sets}

<div class="function-declaration" id="function-adopt-world-sets-1"><pre><code><span class="k">void</span> adopt_world_sets(
    <span class="k">bool</span> queueCreates,
    <span class="k">bool</span> beginningPlay = false);</code></pre></div>

#### `apply_entry_fields` {#function-apply-entry-fields}

<div class="function-declaration" id="function-apply-entry-fields-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; apply_entry_fields(
    <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;fields);</code></pre></div>

#### `apply_entry_fields_with` {#function-apply-entry-fields-with}

<div class="function-declaration" id="function-apply-entry-fields-with-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; apply_entry_fields_with(
    <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue,
    <span class="k">const</span> <a href="../script-class-registry/script-class-info.html">script_class_info</a> &amp;info,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;fields);</code></pre></div>

#### `cached_query` {#function-cached-query}

<div class="function-declaration" id="function-cached-query-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../ecs/query/query.html">ecs::query</a> &amp;cached_query(
    <span class="k">const</span> <a href="script-runtime-query-cache-key.html">query_cache_key</a> &amp;key,
    <span class="k">const</span> <a href="../../ecs/query/query-desc.html">ecs::query_desc</a> &amp;desc);</code></pre></div>

#### `destroy_slots` {#function-destroy-slots}

<div class="function-declaration" id="function-destroy-slots-1"><pre><code><span class="k">void</span> destroy_slots(
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-i32">i32</a>&gt; slots,
    <span class="k">bool</span> callOnDestroy,
    <a href="../script-component/script-entry-id.html">script_entry_id</a> *lastPlace = nullptr);</code></pre></div>

#### `drop_deferred_reservations` {#function-drop-deferred-reservations}

<div class="function-declaration" id="function-drop-deferred-reservations-1"><pre><code><span class="k">void</span> drop_deferred_reservations();</code></pre></div>

#### `enter_phase` {#function-enter-phase}

<div class="function-declaration" id="function-enter-phase-1"><pre><code><span class="k">void</span> enter_phase(
    <a href="../native-api.html#symbol-script-phase">script_phase</a> phase) <span class="k">noexcept</span>;</code></pre></div>

#### `find_reservation` {#function-find-reservation}

<div class="function-declaration" id="function-find-reservation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="script-runtime-deferred-reservation.html">deferred_reservation</a> *find_reservation(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">noexcept</span>;</code></pre></div>

#### `finish_pending_script_work` {#function-finish-pending-script-work}

<div class="function-declaration" id="function-finish-pending-script-work-1"><pre><code><span class="k">void</span> finish_pending_script_work();</code></pre></div>

<p>What was asked of the running scripts takes effect while their assembly is still there.</p>

#### `flush_deferred_commands` {#function-flush-deferred-commands}

<div class="function-declaration" id="function-flush-deferred-commands-1"><pre><code><span class="k">void</span> flush_deferred_commands();</code></pre></div>

#### `force_close_query_scopes` {#function-force-close-query-scopes}

<div class="function-declaration" id="function-force-close-query-scopes-1"><pre><code><span class="k">void</span> force_close_query_scopes();</code></pre></div>

#### `is_ready` {#function-is-ready}

<div class="function-declaration" id="function-is-ready-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_ready() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `keep_what_the_reload_drops` {#function-keep-what-the-reload-drops}

<div class="function-declaration" id="function-keep-what-the-reload-drops-1"><pre><code><span class="k">void</span> keep_what_the_reload_drops(
    <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue) <span class="k">const</span>;</code></pre></div>

#### `leave_phase` {#function-leave-phase}

<div class="function-declaration" id="function-leave-phase-1"><pre><code><span class="k">void</span> leave_phase() <span class="k">noexcept</span>;</code></pre></div>

#### `log_faulted` {#function-log-faulted}

<div class="function-declaration" id="function-log-faulted-1"><pre><code><span class="k">void</span> log_faulted(
    <a href="../../core/types.html#symbol-i32">i32</a> slot,
    <a href="../native-api.html#symbol-script-callback">script_callback</a> callback,
    <span class="k">const</span> <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue) <span class="k">const</span>;</code></pre></div>

#### `mark_started_entries` {#function-mark-started-entries}

<div class="function-declaration" id="function-mark-started-entries-1"><pre><code><span class="k">void</span> mark_started_entries();</code></pre></div>

#### `note_activity_change` {#function-note-activity-change}

<div class="function-declaration" id="function-note-activity-change-1"><pre><code><span class="k">void</span> note_activity_change(
    <span class="k">const</span> <a href="../../ecs/world/world.html">ecs::world</a> &amp;owner,
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

#### `notify_game_event` {#function-notify-game-event}

<div class="function-declaration" id="function-notify-game-event-1"><pre><code><span class="k">void</span> notify_game_event(
    <a href="../native-api.html#symbol-script-game-event">script_game_event</a> event);</code></pre></div>

#### `process_activity_changes` {#function-process-activity-changes}

<div class="function-declaration" id="function-process-activity-changes-1"><pre><code><span class="k">void</span> process_activity_changes();</code></pre></div>

#### `process_pending_creates` {#function-process-pending-creates}

<div class="function-declaration" id="function-process-pending-creates-1"><pre><code><span class="k">void</span> process_pending_creates(
    <span class="k">bool</span> &amp;firstBatch);</code></pre></div>

#### `process_pending_destroys` {#function-process-pending-destroys}

<div class="function-declaration" id="function-process-pending-destroys-1"><pre><code><span class="k">void</span> process_pending_destroys();</code></pre></div>

#### `queue_create` {#function-queue-create}

<div class="function-declaration" id="function-queue-create-1"><pre><code><span class="k">void</span> queue_create(
    <a href="../script-component/script-entry-id.html">script_entry_id</a> id);</code></pre></div>

#### `queue_creates_of_set` {#function-queue-creates-of-set}

<div class="function-declaration" id="function-queue-creates-of-set-1"><pre><code><span class="k">void</span> queue_creates_of_set(
    <a href="../../core/types.html#symbol-u32">u32</a> handle);</code></pre></div>

#### `recheck_live_entities` {#function-recheck-live-entities}

<div class="function-declaration" id="function-recheck-live-entities-1"><pre><code><span class="k">void</span> recheck_live_entities();</code></pre></div>

#### `refresh_live_fields` {#function-refresh-live-fields}

<div class="function-declaration" id="function-refresh-live-fields-1"><pre><code><span class="k">void</span> refresh_live_fields(
    <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue);</code></pre></div>

#### `refresh_pending_time_scale` {#function-refresh-pending-time-scale}

<div class="function-declaration" id="function-refresh-pending-time-scale-1"><pre><code><span class="k">void</span> refresh_pending_time_scale();</code></pre></div>

#### `register_activity_observers` {#function-register-activity-observers}

<div class="function-declaration" id="function-register-activity-observers-1"><pre><code><span class="k">void</span> register_activity_observers();</code></pre></div>

#### `reload_internal` {#function-reload-internal}

<div class="function-declaration" id="function-reload-internal-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; reload_internal(
    <span class="k">const</span> std::filesystem::path &amp;assemblyPath);</code></pre></div>

#### `remap_entry_entities` {#function-remap-entry-entities}

<div class="function-declaration" id="function-remap-entry-entities-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> remap_entry_entities(
    <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue,
    <span class="k">const</span> std::function&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>(ecs::entity)&gt; &amp;remap,
    <span class="k">bool</span> fromFile = false);</code></pre></div>

#### `replace_set_entries` {#function-replace-set-entries}

<div class="function-declaration" id="function-replace-set-entries-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; replace_set_entries(
    <a href="../../core/types.html#symbol-u32">u32</a> handle,
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;in);</code></pre></div>

#### `settle_deferred_reservations` {#function-settle-deferred-reservations}

<div class="function-declaration" id="function-settle-deferred-reservations-1"><pre><code><span class="k">void</span> settle_deferred_reservations();</code></pre></div>

#### `stage_reserved_script` {#function-stage-reserved-script}

<div class="function-declaration" id="function-stage-reserved-script-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-entry-id.html">script_entry_id</a> stage_reserved_script(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    <a href="script-runtime-deferred-reservation.html">deferred_reservation</a> &amp;reservation,
    <a href="../script-component/script-entry.html">script_entry</a> entryValue);</code></pre></div>

#### `swap_to_staged_classes` {#function-swap-to-staged-classes}

<div class="function-declaration" id="function-swap-to-staged-classes-1"><pre><code><span class="k">void</span> swap_to_staged_classes();</code></pre></div>

<p>The staged classes replace the active ones: the instances leave with their fields kept, the assembly loaded before is unloaded, and what the new classes describe is created again.</p>

#### `switch_target` {#function-switch-target}

<div class="function-declaration" id="function-switch-target-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../script-component/script-entry-id.html">script_entry_id</a> switch_target(
    <a href="../../core/types.html#symbol-i32">i32</a> slot) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `take_scope_state` {#function-take-scope-state}

<div class="function-declaration" id="function-take-scope-state-1"><pre><code>[[<span class="na">nodiscard</span>]] std::unique_ptr&lt;<a href="script-runtime-query-scope-state.html">query_scope_state</a>&gt; take_scope_state(
    <a href="../../core/types.html#symbol-usize">usize</a> chunkCount);</code></pre></div>

#### `unregister_activity_observers` {#function-unregister-activity-observers}

<div class="function-declaration" id="function-unregister-activity-observers-1"><pre><code><span class="k">void</span> unregister_activity_observers();</code></pre></div>

#### `warn_missing_class_once` {#function-warn-missing-class-once}

<div class="function-declaration" id="function-warn-missing-class-once-1"><pre><code><span class="k">void</span> warn_missing_class_once(
    <span class="k">const</span> <a href="../script-component/script-entry.html">script_entry</a> &amp;entryValue,
    <a href="../../ecs/entity/entity.html">ecs::entity</a> owner);</code></pre></div>

#### `write_set_entries_json` {#function-write-set-entries-json}

<div class="function-declaration" id="function-write-set-entries-json-1"><pre><code><span class="k">void</span> write_set_entries_json(
    <span class="k">const</span> <a href="../script-component/script-set.html">script_set</a> &amp;set,
    <a href="../../core/json/writer/json-writer.html">core::json::writer</a> &amp;out);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-initialize"></a>
<a id="function-initialize-1"></a>
<a id="function-void"></a>
<a id="function-void-1"></a>
<a id="function-void-2"></a>
<!-- doc-legacy-anchors:end -->
