---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Entity
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>An entity handle: the packed 64-bit id (index | generation &lt;&lt; 32) and nothing else. Every member calls native on the main thread. One failure convention: predicates, finders and getters of identity (<code><a href="Entity.html#property-isalive">IsAlive</a></code>, <code><a href="Entity.html#function-hascomponent">HasComponent</a></code>, <code><a href="Entity.html#function-trygetcomponent">TryGetComponent</a></code>, <code><a href="../Conjure.Components/Name.html">Name</a></code>, <code><a href="../Conjure.Components/Tag.html">Tag</a></code>, <code><a href="Entity.html#function-getscript">GetScript</a></code>) answer <code>false</code> / "" / <code>null</code> for a dead entity; <code><a href="Entity.html#function-getcomponent">GetComponent</a></code>, <code><a href="Entity.html#function-addcomponent">AddComponent</a></code>, <code><a href="Entity.html#function-setcomponent">SetComponent</a></code>, <code><a href="Entity.html#function-addscript">AddScript</a></code> and every setter throw, <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the component is missing or already present (or the world refuses the change); <code><a href="Entity.html#function-removecomponent">RemoveComponent</a></code> and <code><a href="Entity.html#function-destroy">Destroy</a></code> return <code>false</code> when there was nothing to do (the List.Remove idiom). An entity <code><a href="Entity.html#function-create">Create</a></code> (or <code><a href="Entity.html#function-createmany">CreateMany</a></code>, or <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code>) reserved inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope is not alive until the scope closes: <code><a href="Entity.html#property-isalive">IsAlive</a></code>, <code><a href="Entity.html#function-hascomponent">HasComponent</a></code>, <code><a href="Entity.html#function-trygetcomponent">TryGetComponent</a></code>, <code><a href="../Conjure.Components/Name.html">Name</a></code>, <code><a href="../Conjure.Components/Tag.html">Tag</a></code> and the other getters answer as for a dead entity and <code><a href="Entity.html#function-getcomponent">GetComponent</a></code> throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code>. <code><a href="Entity.html#function-addcomponent">AddComponent</a></code>, <code><a href="Entity.html#function-setcomponent">SetComponent</a></code>, <code><a href="Entity.html#function-setcomponentenabled">SetComponentEnabled</a></code>, <code><a href="Entity.html#function-removecomponent">RemoveComponent</a></code>, <code><a href="Entity.html#function-addscript">AddScript</a></code>, <code><a href="Entity.html#function-destroy">Destroy</a></code>, and the <code><a href="../Conjure.Components/Name.html">Name</a></code>, <code><a href="../Conjure.Components/Tag.html">Tag</a></code>, <code><a href="../Conjure.Components/Layer.html">Layer</a></code>, and <code><a href="Entity.html#property-enabled">Enabled</a></code> setters apply at scope close (the component requests in call order, <code><a href="Entity.html#property-enabled">Enabled</a></code> once the entity exists), so the entity exists with its components then; <code><a href="Entity.html#function-destroy">Destroy</a></code> on a <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> root cancels the instantiation. The writes of the component facades (<code><a href="Transform.html">Transform</a></code>, <code><a href="Rigidbody.html">Rigidbody</a></code>, <code><a href="CharacterController.html">CharacterController</a></code>, <code><a href="AudioSource.html">AudioSource</a></code>) on a reserved entity are kept and made in call order right after the scope closed, and their reads throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then.</p>

## Syntax

```csharp
public readonly struct Entity : IEquatable<Entity>
```

<!-- doc-content:notes:start -->
[`AddScript`](#function-addscript) works inside a [`ComponentQuery`](../Conjure.Dod/ComponentQuery.md) scope on any
live entity, whether it has scripts already or not, as well as on an entity [`Create`](#function-create) reserved
in the scope. As with the other structural requests, nothing happens before the scope closes: the engine then
creates the script at the end of the phase, as it does for a script added outside a scope. Until then
[`GetScript`](#function-getscript) returns `null` for it. If the scope also destroys the entity, the destroy wins and
the script is never created.
<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-entity-1"><td><code class="signature">Entity(
    <span class="k">ulong</span> id)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-id"><td><code class="signature"><span class="k">readonly</span> <span class="k">ulong</span> Id</code></td><td><p>The number that identifies this entity. A new entity never gets the number of a destroyed one. Zero means no entity.</p></td></tr>
<tr id="field-maxspawncount"><td><code class="signature"><span class="k">const</span> <span class="k">int</span> MaxSpawnCount = <span class="mi">65536</span></code></td><td><p>The most entities one <code><a href="Entity.html#function-spawn">Spawn</a></code> call creates.</p></td></tr>
<tr id="field-null"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="Entity.html">Entity</a> Null</code></td><td><p>A reference to no entity. An <code><a href="Entity.html">Entity</a></code> field holds this until you set it.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-audiosource"><td><code class="signature"><a href="AudioSource.html">AudioSource</a> AudioSource { <span class="k">get</span>; }</code></td><td><p>The audio source facade of this entity.</p></td></tr>
<tr id="property-charactercontroller"><td><code class="signature"><a href="CharacterController.html">CharacterController</a> CharacterController { <span class="k">get</span>; }</code></td><td><p>The character controller facade of this entity.</p></td></tr>
<tr id="property-childcount"><td><code class="signature"><span class="k">int</span> ChildCount { <span class="k">get</span>; }</code></td><td><p>The number of children.</p></td></tr>
<tr id="property-enabled"><td><code class="signature"><span class="k">bool</span> Enabled { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The self enabled state (no <code><a href="../Conjure.Components/Disabled.html">Disabled</a></code> component); <code>false</code> for a dead entity. Setting it inside a query scope is deferred to the scope end, also on an entity reserved in that scope, which then exists with the state; setting it on a dead entity throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code>. Switching this entity off hides it and all its children, stops their script updates, silences their sounds, and stops their collisions.</p></td></tr>
<tr id="property-generation"><td><code class="signature"><span class="k">uint</span> Generation { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-guid"><td><code class="signature"><a href="AssetId.html">AssetId</a> Guid { <span class="k">get</span>; }</code></td><td><p>The editor identity (<code><a href="../Conjure.Components/EntityGuid.html">EntityGuid</a></code>); a <code>null</code> id without one or for a dead entity.</p></td></tr>
<tr id="property-index"><td><code class="signature"><span class="k">uint</span> Index { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-isactiveinhierarchy"><td><code class="signature"><span class="k">bool</span> IsActiveInHierarchy { <span class="k">get</span>; }</code></td><td><p>True when the entity is alive, enabled itself (no <code><a href="../Conjure.Components/Disabled.html">Disabled</a></code>) and under no disabled ancestor (no <code><a href="../Conjure.Components/Inactive.html">Inactive</a></code>): the state the renderer's extraction and <code><a href="Camera.html#property-main">Camera.Main</a></code> honour. False for a dead entity and for one reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope until the scope closes. A change made inside a query scope shows once the scope closes, when the scene applies it. In a world without scenes, where the two tags are not registered, no entity can carry them and every live entity is active.</p></td></tr>
<tr id="property-isalive"><td><code class="signature"><span class="k">bool</span> IsAlive { <span class="k">get</span>; }</code></td><td><p>True when the entity exists. False for a dead entity and for one <code><a href="Entity.html#function-create">Create</a></code> reserved inside the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope, which exists once the scope closes.</p></td></tr>
<tr id="property-isnull"><td><code class="signature"><span class="k">bool</span> IsNull { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-layer"><td><code class="signature"><span class="k">int</span> Layer { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The layer index 0..31 (0 without a layer component; -1 for a dead entity). The setter rejects values outside 0..31 with <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> and throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity; on an entity reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the layer is recorded and the getter answers -1 until the scope closes.</p></td></tr>
<tr id="property-line"><td><code class="signature"><a href="Line.html">Line</a> Line { <span class="k">get</span>; }</code></td><td><p>Replace or restore this object's <code><a href="Line.html">Line</a></code> points.</p></td></tr>
<tr id="property-name"><td><code class="signature"><span class="k">string</span> Name { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The name given at creation (<code><a href="Entity.html#function-create">Entity.Create</a></code>), by the scene or by this setter; "" when none and for a dead entity. Setting it renames the entity (the <code><a href="../Conjure.Components/Name.html">Name</a></code> component; "" or <code>null</code> clears it) and throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity. On an entity <code><a href="Entity.html#function-create">Create</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the rename is recorded: the getter answers "" until the scope closes and the entity is created named.</p></td></tr>
<tr id="property-parent"><td><code class="signature"><a href="Entity.html">Entity</a> Parent { <span class="k">get</span>; }</code></td><td><p>The parent, or <code><a href="Entity.html#field-null">Null</a></code> for a root.</p></td></tr>
<tr id="property-rigidbody"><td><code class="signature"><a href="Rigidbody.html">Rigidbody</a> Rigidbody { <span class="k">get</span>; }</code></td><td><p>The rigid body facade of this entity.</p></td></tr>
<tr id="property-root"><td><code class="signature"><a href="Entity.html">Entity</a> Root { <span class="k">get</span>; }</code></td><td><p>The topmost ancestor (the entity itself for a root; <code><a href="Entity.html#field-null">Null</a></code> for a dead entity).</p></td></tr>
<tr id="property-spriteanimation"><td><code class="signature"><a href="SpriteAnimation.html">SpriteAnimation</a> SpriteAnimation { <span class="k">get</span>; }</code></td><td><p>Plays and stops clips from this object's sprite sheet.</p></td></tr>
<tr id="property-tag"><td><code class="signature"><span class="k">string</span> Tag { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The gameplay tag's text: "" without a tag, for a dead entity, and for a tag that has a hash but no text in the engine (one written as a <code><a href="../Conjure.Components/StringId.html#function-of">StringId.Of</a></code> value into the <code><a href="../Conjure.Components/Tag.html">Tag</a></code> component; <code><a href="Entity.html#property-tagid">TagId</a></code> still tells it apart). Setting it tags the entity (the <code><a href="../Conjure.Components/Tag.html">Tag</a></code> component; "" or <code>null</code> removes the tag) and throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity; on an entity reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the tag is recorded and the getter answers "" until the scope closes. Compare <code><a href="Entity.html#property-tagid">TagId</a></code> in hot loops: this getter builds a string.</p></td></tr>
<tr id="property-tagid"><td><code class="signature"><a href="../Conjure.Components/StringId.html">StringId</a> TagId { <span class="k">get</span>; }</code></td><td><p>The gameplay tag as an id, for comparisons that allocate nothing (<code><a href="../Conjure.Components/StringId.html#field-null">StringId.Null</a></code> without a tag or for a dead entity).</p></td></tr>
<tr id="property-trail"><td><code class="signature"><a href="Trail.html">Trail</a> Trail { <span class="k">get</span>; }</code></td><td><p>Control the trail left by this object.</p></td></tr>
<tr id="property-transform"><td><code class="signature"><a href="Transform.html">Transform</a> Transform { <span class="k">get</span>; }</code></td><td><p>The transform facade of this entity.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `AddComponent` {#function-addcomponent}

<div class="function-declaration" id="function-addcomponent-1"><pre><code><span class="k">public</span> <span class="k">void</span> AddComponent&lt;T&gt;(
    <span class="k">in</span> T value)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Adds the component with <code>value</code> (its <code><a href="AssetRef-1.html">AssetRef</a></code> fields bound first). Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity already has it (or, with it absent, when the world refuses the structural change). Inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the add is deferred to the scope end even on an entity <code><a href="Entity.html#function-create">Create</a></code> reserved in that scope, which is then created with the component: at the flush the add writes its whole value over a component the entity holds by then (a second add of T in the scope included), the fields the engine keeps for itself (<code><a href="../Conjure.Components/AudioSourceData.html">AudioSourceData</a></code>'s PlaybackRequest, IsPlaying and Handle) too, where <code><a href="Entity.html#function-setcomponent">SetComponent</a></code> keeps their live values; one the flush cannot apply (the entity died meanwhile) is skipped with a DEBUG count; after a <code><a href="Entity.html#function-destroy">Destroy</a></code> recorded in the scope the add is dropped with the entity, without a count. An invalid <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> at the call, even inside a scope. Use finite values and a rotation longer than 1e-6. Rotations outside the unit tolerance are normalised.</p>

#### `AddScript` {#function-addscript}

<div class="function-declaration" id="function-addscript-1"><pre><code><span class="k">public</span> <span class="k">void</span> AddScript&lt;T&gt;()
    <span class="k">where</span> T : <a href="ScriptBehaviour.html">ScriptBehaviour</a></code></pre></div>

<p>Queues a script of class T on the entity; the instance exists after the current phase's flush. On an entity <code><a href="Entity.html#function-create">Create</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the script is recorded and the entity is created with it when the scope closes (a later <code><a href="Entity.html#function-destroy">Destroy</a></code>, or a removal of its scripts, drops it). Inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the first script of a live entity is recorded too and added when the scope closes, like the other structural requests; until then <code><a href="Entity.html#function-getscript">GetScript</a></code> does not see it. Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> if the entity already has this exact class, has eight scripts, or the script runtime is unavailable. A queued, missing or switched-off script counts. Use <code><a href="Entity.html#function-getscript">GetScript</a></code>&lt;T&gt;() to change the existing instance once created. If a prefab created inside a query already supplies T, Conjure keeps the prefab's script and reports the duplicate when the query closes.</p>

#### `Create` {#function-create}

<div class="function-declaration" id="function-create-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="Entity.html">Entity</a> Create(
    <span class="k">string</span> name = <span class="s">""</span>)</code></pre></div>

<p>Creates an entity now. Inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the id is reserved and the entity exists once the scope closes: until then it is not alive (<code><a href="Entity.html#property-isalive">IsAlive</a></code>, <code><a href="Entity.html#function-hascomponent">HasComponent</a></code> and <code><a href="Entity.html#function-getcomponent">GetComponent</a></code> answer as for a dead entity), and <code><a href="Entity.html#function-addcomponent">AddComponent</a></code>, <code><a href="Entity.html#function-setcomponent">SetComponent</a></code>, <code><a href="Entity.html#function-removecomponent">RemoveComponent</a></code>, <code><a href="Entity.html#function-addscript">AddScript</a></code> and <code><a href="Entity.html#function-destroy">Destroy</a></code> on it are recorded and applied in call order when the scope closes, so the entity is created with its components and scripts. The facade writes (<code><a href="Transform.html">Transform</a></code>, <code><a href="Rigidbody.html">Rigidbody</a></code>, <code><a href="CharacterController.html">CharacterController</a></code>, <code><a href="AudioSource.html">AudioSource</a></code>) on it are kept and made in call order right after that, once the scope closed; the facade reads throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then.</p>

#### `CreateMany` {#function-createmany}

<div class="function-declaration" id="function-createmany-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> CreateMany(
    <span class="k">int</span> count,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>)</code></pre></div>

<p>Creates <code>count</code> entities with identity transforms under <code>parent</code> (<code><a href="Entity.html#field-null">Null</a></code> = roots) into <code>entities</code>, which must hold at least <code>count</code>; returns the number created. Inside a query scope the ids are reserved and the entities exist once the scope closes; <code><a href="Entity.html#function-addcomponent">AddComponent</a></code>, <code><a href="Entity.html#function-setcomponent">SetComponent</a></code>, <code><a href="Entity.html#function-removecomponent">RemoveComponent</a></code>, <code><a href="Entity.html#function-addscript">AddScript</a></code> and <code><a href="Entity.html#function-destroy">Destroy</a></code> on them are recorded and applied in call order then, and the facade writes on them are made right after, as for <code><a href="Entity.html#function-create">Entity.Create</a></code>.</p>

#### `Destroy` {#function-destroy}

<div class="function-declaration" id="function-destroy-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Destroy()</code></pre></div>

<p>Destroys the entity: at once when it has no live scripts (inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope, once the scope closes), otherwise at the end of the phase after their OnDestroy ran with the entity alive. An entity <code><a href="Entity.html#function-create">Create</a></code> (or <code><a href="Entity.html#function-createmany">CreateMany</a></code>) reserved in the current scope is never created: the destroy wins over everything recorded on it. On the root of a <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> reserved in the current scope it cancels the instantiation, so neither the root nor any entity of the prefab is created. False when there was nothing to destroy (a dead entity); it never throws for that.</p>

#### `Duplicate` {#function-duplicate}

<div class="function-declaration" id="function-duplicate-1"><pre><code><span class="k">public</span> <a href="Entity.html">Entity</a> Duplicate()</code></pre></div>

<p>Deep-copies the entity and its subtree (scripts included) next to it; returns the copy's root. Inside a query scope the structure is locked: <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code>.</p>

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="Entity.html">Entity</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `Find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="Entity.html">Entity</a> Find(
    <span class="k">string</span> name)</code></pre></div>

<p>A live entity with this name, or <code><a href="Entity.html#field-null">Null</a></code> ("" finds nothing). While a scene is active its names answer, the authored ones included: when several entities carry the name, the first in world order (the order the scene's entities sit in the world, not the hierarchy or the scene file). Without an active scene, any one of the entities a script named.</p>

#### `FindByGuid` {#function-findbyguid}

<div class="function-declaration" id="function-findbyguid-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="Entity.html">Entity</a> FindByGuid(
    <a href="AssetId.html">AssetId</a> guid)</code></pre></div>

<p>The entity carrying this guid, or <code><a href="Entity.html#field-null">Null</a></code>.</p>

#### `FindByLayer` {#function-findbylayer}

<div class="function-declaration" id="function-findbylayer-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> FindByLayer(
    <span class="k">int</span> layer,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities)</code></pre></div>

<p>Copies up to <code>entities.Length</code> live entities on <code>layer</code> and returns the total count.</p>

#### `FindByTag` {#function-findbytag}

<div class="function-declaration" id="function-findbytag-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> FindByTag(
    <span class="k">string</span> tag,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities)</code></pre></div>

<p>Copies up to <code>entities.Length</code> live entities tagged <code>tag</code> and returns the total count.</p>

#### `GetChildren` {#function-getchildren}

<div class="function-declaration" id="function-getchildren-1"><pre><code><span class="k">public</span> <span class="k">int</span> GetChildren(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; children)</code></pre></div>

<p>Copies up to <code>children.Length</code> children in sibling order and returns the total number of children.</p>

#### `GetComponent` {#function-getcomponent}

<div class="function-declaration" id="function-getcomponent-1"><pre><code><span class="k">public</span> T GetComponent&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>A copy of the component. Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity (also for one <code><a href="Entity.html#function-create">Create</a></code> reserved inside the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope, until the scope closes) and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity lacks it.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `GetScript` {#function-getscript}

<div class="function-declaration" id="function-getscript-1"><pre><code><span class="k">public</span> T? GetScript&lt;T&gt;()
    <span class="k">where</span> T : <a href="ScriptBehaviour.html">ScriptBehaviour</a></code></pre></div>

<p>The first live script of type T on the entity, or <code>null</code> (also for a dead entity, and for a script <code><a href="Entity.html#function-addscript">AddScript</a></code> recorded inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope until the scope closes and the phase's flush creates it).</p>

#### `HasComponent` {#function-hascomponent}

<div class="function-declaration" id="function-hascomponent-1"><pre><code><span class="k">public</span> <span class="k">bool</span> HasComponent&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>True when the entity carries a T; <code>false</code> for a dead entity (a predicate never throws for that), and for one <code><a href="Entity.html#function-create">Create</a></code> reserved inside the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope even after an <code><a href="Entity.html#function-addcomponent">AddComponent</a></code> of T: the component exists once the scope closes. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when T does not resolve to a registered component.</p>

#### `HasTag` {#function-hastag}

<div class="function-declaration" id="function-hastag-1"><pre><code><span class="k">public</span> <span class="k">bool</span> HasTag(
    <span class="k">string</span> tag)</code></pre></div>

<p>True when <code><a href="Entity.html#property-tagid">TagId</a></code> equals <code><a href="../Conjure.Components/StringId.html#function-of">StringId.Of</a></code>(tag); <code><a href="Entity.html#function-hastag">HasTag</a></code>("") asks whether the entity has no tag (<code>true</code> for a dead entity as well).</p>

#### `IsComponentEnabled` {#function-iscomponentenabled}

<div class="function-declaration" id="function-iscomponentenabled-1"><pre><code><span class="k">public</span> <span class="k">bool</span> IsComponentEnabled&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>True when this entity has a switchable T and its own switch is on, even under a disabled parent. Returns <code>false</code> for a dead entity, a missing component, or a type without a switch. Inside a query, reads the state from before the query opened.</p>

#### `RemoveComponent` {#function-removecomponent}

<div class="function-declaration" id="function-removecomponent-1"><pre><code><span class="k">public</span> <span class="k">bool</span> RemoveComponent&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Removes the component (inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope, at the scope end) and returns <code>true</code>; <code>false</code> when there was nothing to remove, because the entity lacks it or is dead. It never throws for that. On an entity <code><a href="Entity.html#function-create">Create</a></code> reserved in the current scope it removes, in call order, what <code><a href="Entity.html#function-addcomponent">AddComponent</a></code> recorded before it: <code>true</code> after an <code><a href="Entity.html#function-addcomponent">AddComponent</a></code> of T (the entity is then created without it), <code>false</code> when none was recorded. On the root of a <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> reserved in the scope it is always recorded and returns <code>true</code>, since the prefab's components are not known before the scope closes.</p>

#### `SetComponent` {#function-setcomponent}

<div class="function-declaration" id="function-setcomponent-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetComponent&lt;T&gt;(
    <span class="k">in</span> T value)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Overwrites the component with <code>value</code> (its <code><a href="AssetRef-1.html">AssetRef</a></code> fields bound first). Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity lacks it. On an entity <code><a href="Entity.html#function-create">Create</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope a valid write is recorded and applied in call order when the scope closes, after the <code><a href="Entity.html#function-addcomponent">AddComponent</a></code> calls before it, and skipped with a DEBUG count when no <code><a href="Entity.html#function-addcomponent">AddComponent</a></code> of T is left on the entity at the scope end (none was made, or a later <code><a href="Entity.html#function-removecomponent">RemoveComponent</a></code> took it). On a live entity, fields the engine keeps for itself (<code><a href="../Conjure.Components/AudioSourceData.html">AudioSourceData</a></code>'s PlaybackRequest, IsPlaying and Handle) keep their live values. Writing <code><a href="../Conjure.Components/Parent.html">Parent</a></code> keeps the local transform. The hierarchy updates before transforms are drawn, and an invalid parent makes the entity a root. Use <code><a href="Transform.html#function-setparent">Transform.SetParent</a></code> to choose which pose to keep. An invalid <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> at the call, even inside a scope. Use finite values and a rotation longer than 1e-6. Rotations outside the unit tolerance are normalised.</p>

#### `SetComponentEnabled` {#function-setcomponentenabled}

<div class="function-declaration" id="function-setcomponentenabled-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetComponentEnabled&lt;T&gt;(
    <span class="k">bool</span> enabled)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Turns T on or off without removing its data. <code><a href="Entity.html#function-hascomponent">HasComponent</a></code>, <code><a href="Entity.html#function-getcomponent">GetComponent</a></code>, and <code><a href="Entity.html#function-setcomponent">SetComponent</a></code> still work when T is off. Inside a query this takes effect when the outermost scope closes, in call order with <code><a href="Entity.html#function-addcomponent">AddComponent</a></code>, including on a newly created entity. Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity, or <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> if T is missing or has no switch.</p>

#### `SetName` {#function-setname}

<div class="function-declaration" id="function-setname-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetName(
    <span class="k">string</span> name)</code></pre></div>

<p><strong>Obsolete.</strong> Set the <code><a href="../Conjure.Components/Name.html">Name</a></code> property instead.</p><p>Renames the entity; the <code><a href="../Conjure.Components/Name.html">Name</a></code> property's setter does the same and is the one to use.</p>

#### `SetTag` {#function-settag}

<div class="function-declaration" id="function-settag-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetTag(
    <span class="k">string</span> tag)</code></pre></div>

<p><strong>Obsolete.</strong> use <code><a href="../Conjure.Components/Tag.html">Tag</a></code></p><p>Sets the gameplay tag; the <code><a href="../Conjure.Components/Tag.html">Tag</a></code> property's setter does the same and is the one to use.</p>

#### `Spawn` {#function-spawn}

<div class="function-declaration" id="function-spawn-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> Spawn&lt;T1&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T1&gt; c1,
    <a href="SpawnOptions.html">SpawnOptions</a> options = SpawnOptions.None,
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span></code></pre></div>

<p>Spawns entities.Length entities holding T1 and writes their ids to <code>entities</code>; returns the count. An empty <code>entities</code> returns 0 without calling native. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> above <code><a href="Entity.html#field-maxspawncount">MaxSpawnCount</a></code>, <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a component span whose length is neither 1 nor entities.Length or a request native refuses (a refused or repeated component type, a parent without <code><a href="SpawnOptions.html#member-sceneentities">SpawnOptions.SceneEntities</a></code>, unknown options), <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead parent and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> for an unregistered T1. A <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> with a non-finite component or a rotation of length at most 1e-6 throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> before any entity is created. Rotations outside the unit tolerance are normalised.</p>

<div class="function-declaration" id="function-spawn-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> Spawn&lt;T1, T2&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T1&gt; c1,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T2&gt; c2,
    <a href="SpawnOptions.html">SpawnOptions</a> options = SpawnOptions.None,
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span></code></pre></div>

<p>Spawn&lt;T1&gt; with two components, added in argument order. An invalid <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> before any entity is created.</p>

<div class="function-declaration" id="function-spawn-3"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> Spawn&lt;T1, T2, T3&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T1&gt; c1,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T2&gt; c2,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T3&gt; c3,
    <a href="SpawnOptions.html">SpawnOptions</a> options = SpawnOptions.None,
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span></code></pre></div>

<p>Spawn&lt;T1&gt; with three components, added in argument order. An invalid <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> before any entity is created.</p>

<div class="function-declaration" id="function-spawn-4"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> Spawn&lt;T1, T2, T3, T4&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T1&gt; c1,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T2&gt; c2,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T3&gt; c3,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T4&gt; c4,
    <a href="SpawnOptions.html">SpawnOptions</a> options = SpawnOptions.None,
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span>
    <span class="k">where</span> T4 : <span class="k">unmanaged</span></code></pre></div>

<p>Spawn&lt;T1&gt; with four components, added in argument order. An invalid <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> before any entity is created.</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

#### `TryGetComponent` {#function-trygetcomponent}

<div class="function-declaration" id="function-trygetcomponent-1"><pre><code><span class="k">public</span> <span class="k">bool</span> TryGetComponent&lt;T&gt;(
    <span class="k">out</span> T value)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Copies the component into <code>value</code> and returns <code>true</code>; <code>false</code> (and default) when the entity lacks it or is dead, or was <code><a href="Entity.html#function-create">Create</a></code> reserved inside the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="Entity.html">Entity</a> left,
    <a href="Entity.html">Entity</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="Entity.html">Entity</a> left,
    <a href="Entity.html">Entity</a> right)</code></pre></div>
