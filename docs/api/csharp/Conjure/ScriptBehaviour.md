---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# ScriptBehaviour
<!-- doc-template:csharp-type -->

|---|---|
| Type | Abstract class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Base class of every script. Override the callbacks you need; the engine calls them on the main thread inside its exclusive scripting systems. Public fields and [<code><a href="SerializeFieldAttribute.html">SerializeField</a></code>] fields of supported types are saved with the scene and survive hot reload.</p>

## Syntax

```csharp
public abstract class ScriptBehaviour
```

<!-- doc-content:notes:start -->
## Charge While Inside A Trigger

Give a charging pad a **Box Collider** with **Is Trigger** ticked. Attach this script to the player with
a **Rigid Body** and a collider. Give the pad the unique name `Charger`.
After entry, each fixed step inside the pad adds charge, even when the player falls asleep inside a static trigger.

```csharp
using Conjure;

namespace Game;

public sealed class ChargeOnPad : ScriptBehaviour
{
    public float Charge;

    protected override void OnTriggerStay(Entity other)
    {
        if (other.IsAlive && other.Name == "Charger")
        {
            Charge += 10.0f * Time.FixedDeltaTime;
        }
    }
}
```

Conjure delivers the previous physics step's contacts before `OnFixedUpdate`. Entry and exit have
their own callbacks, so those two steps add no charge and a very short visit earns none. Under heavy
contact load, a stay can be skipped. To time a visit from entry to exit, use `OnTriggerEnter` and
`OnTriggerExit` to track the occupant and run the clock in `OnFixedUpdate`.
<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-scriptbehaviour-1"><td><code class="signature"><span class="k">protected</span> ScriptBehaviour()</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-disabledcallbacks"><td><code class="signature"><span class="k">ushort</span> DisabledCallbacks { <span class="k">get</span>; }</code></td><td><p>Callbacks disabled after three consecutive faults (bits of ScriptCallback).</p></td></tr>
<tr id="property-enabled"><td><code class="signature"><span class="k">bool</span> Enabled { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>This script's own switch. Reads back immediately, even in <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code>. Activity changes at the next callback boundary described by <code><a href="ScriptBehaviour.html#property-isactive">IsActive</a></code>. A destroyed script returns <code>false</code> and rejects writes with <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code>.</p></td></tr>
<tr id="property-entity"><td><code class="signature"><a href="Entity.html">Entity</a> Entity { <span class="k">get</span>; }</code></td><td><p>The entity this script is attached to.</p></td></tr>
<tr id="property-hasstarted"><td><code class="signature"><span class="k">bool</span> HasStarted { <span class="k">get</span>; }</code></td><td><p>True once <code><a href="ScriptBehaviour.html#function-onstart">OnStart</a></code> ran (or the instance was created as already started after a reload).</p></td></tr>
<tr id="property-isactive"><td><code class="signature"><span class="k">bool</span> IsActive { <span class="k">get</span>; }</code></td><td><p>True while the script runs. It must be switched on, its entity alive, and neither the entity nor an ancestor disabled as of the last point where activity changes take effect (every flush of the pending creates and destroys, which runs at the end of each phase and at the frame's begin and end, the start of each phase and collision dispatch, and before a hot reload or an edit of the entity's scripts), so it stays <code>true</code> for the rest of the phase in which the entity was disabled. It reads <code>false</code> inside <code><a href="ScriptBehaviour.html#function-ondisable">OnDisable</a></code> and <code><a href="ScriptBehaviour.html#function-ondestroy">OnDestroy</a></code> and after the instance was destroyed. While it is <code>false</code> the script gets no update or collision callbacks.</p></td></tr>
<tr id="property-transform"><td><code class="signature"><a href="Transform.html">Transform</a> Transform { <span class="k">get</span>; }</code></td><td><p>The entity's transform facade.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `AddComponent` {#function-addcomponent}

<div class="function-declaration" id="function-addcomponent-1"><pre><code><span class="k">public</span> <span class="k">void</span> AddComponent&lt;T&gt;(
    <span class="k">in</span> T value)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p><code><a href="Entity.html#function-addcomponent">Entity.AddComponent</a></code>: <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity, <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity already has it. Inside a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the add waits for the scope end and then writes over a component the entity holds by then; an invalid <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> at the call, even there.</p>

#### `Destroy` {#function-destroy}

<div class="function-declaration" id="function-destroy-1"><pre><code><span class="k">public</span> <span class="k">void</span> Destroy()</code></pre></div>

<p>Destroys the entity (<code><a href="ScriptBehaviour.html#function-ondestroy">OnDestroy</a></code> runs with the entity still alive, at the end of the phase); does nothing when the entity is already dead (<code><a href="Entity.html#function-destroy">Entity.Destroy</a></code> returns <code>false</code> for that).</p>

#### `GetComponent` {#function-getcomponent}

<div class="function-declaration" id="function-getcomponent-1"><pre><code><span class="k">public</span> T GetComponent&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p><code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code>: a copy of the component; <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity, <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity lacks it.</p>

#### `GetScript` {#function-getscript}

<div class="function-declaration" id="function-getscript-1"><pre><code><span class="k">public</span> T? GetScript&lt;T&gt;()
    <span class="k">where</span> T : <a href="ScriptBehaviour.html">ScriptBehaviour</a></code></pre></div>

<p>Another script on the same entity, or <code>null</code>.</p>

#### `HasComponent` {#function-hascomponent}

<div class="function-declaration" id="function-hascomponent-1"><pre><code><span class="k">public</span> <span class="k">bool</span> HasComponent&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p><code><a href="Entity.html#function-hascomponent">Entity.HasComponent</a></code>: <code>true</code> when the entity carries a T, <code>false</code> for a dead entity.</p>

#### `IsComponentEnabled` {#function-iscomponentenabled}

<div class="function-declaration" id="function-iscomponentenabled-1"><pre><code><span class="k">public</span> <span class="k">bool</span> IsComponentEnabled&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>True when this entity has a switchable T that is on. Reads the old state until an open query closes.</p>

#### `RemoveComponent` {#function-removecomponent}

<div class="function-declaration" id="function-removecomponent-1"><pre><code><span class="k">public</span> <span class="k">bool</span> RemoveComponent&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p><code><a href="Entity.html#function-removecomponent">Entity.RemoveComponent</a></code>: <code>true</code> when removed, <code>false</code> when there was nothing to remove.</p>

#### `SetComponent` {#function-setcomponent}

<div class="function-declaration" id="function-setcomponent-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetComponent&lt;T&gt;(
    <span class="k">in</span> T value)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p><code><a href="Entity.html#function-setcomponent">Entity.SetComponent</a></code>: <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity, <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity lacks it.</p>

#### `SetComponentEnabled` {#function-setcomponentenabled}

<div class="function-declaration" id="function-setcomponentenabled-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetComponentEnabled&lt;T&gt;(
    <span class="k">bool</span> enabled)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Switches T on this entity, keeping its data. Inside a query the switch waits for the outermost scope to close. Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity or <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> for a missing component or one with no switch.</p>

### Protected

#### `After` {#function-after}

<div class="function-declaration" id="function-after-1"><pre><code><span class="k">protected</span> <a href="Timer.html">Timer</a> After(
    <span class="k">float</span> seconds,
    <a href="https://learn.microsoft.com/dotnet/api/system.action">Action</a> callback,
    <span class="k">bool</span> unscaled = <span class="k">false</span>)</code></pre></div>

<p>Call once after a nonnegative number of seconds, on the main thread after Start and before Update. Use <code>After(0.5f, Jump)</code> to wait half a game second. Zero waits for the next advancing Update. Inactive owners and editor Pause freeze the wait. Pass unscaled: <code>true</code> to ignore the game time scale.</p>

#### `Every` {#function-every}

<div class="function-declaration" id="function-every-1"><pre><code><span class="k">protected</span> <a href="Timer.html">Timer</a> Every(
    <span class="k">float</span> seconds,
    <a href="https://learn.microsoft.com/dotnet/api/system.action">Action</a> callback,
    <span class="k">bool</span> unscaled = <span class="k">false</span>)</code></pre></div>

<p>Call at a positive interval on the same clock as <code><a href="ScriptBehaviour.html#function-after">After</a></code>, at most once per frame. For example, <code>Every(1f, Spawn)</code> calls Spawn once per game second. Restart timers in <code><a href="ScriptBehaviour.html#function-onreload">OnReload</a></code>.</p>

#### `OnCollisionEnter` {#function-oncollisionenter}

<div class="function-declaration" id="function-oncollisionenter-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnCollisionEnter(
    <span class="k">in</span> <a href="Collision.html">Collision</a> collision)</code></pre></div>

<p>Runs when this entity's body starts touching a solid body, with the other entity, the contact point, the normal and the impulse of the hit. A fixed step with more contacts than the project's <code>max_contact_events_per_step</code> reports some of them a step or more late. A late enter has an impulse of 0, or only that of another part of the body that touched in the step that reports it, and a contact that ends before its late enter was reported calls neither this nor <code><a href="ScriptBehaviour.html#function-oncollisionexit">OnCollisionExit</a></code>. With several collision steps a fast body can touch, leave and touch again within one fixed step: a contact that begins twice calls this once, with the impulses of both hits added up, and one that was touching, left and touches again calls neither this nor <code><a href="ScriptBehaviour.html#function-oncollisionexit">OnCollisionExit</a></code>. When a child's solid collider joins a parent's body, only scripts on the entity with the <code><a href="Rigidbody.html">Rigidbody</a></code> receive this for that side of the contact. Move the handler there to keep receiving it.</p>

#### `OnCollisionExit` {#function-oncollisionexit}

<div class="function-declaration" id="function-oncollisionexit-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnCollisionExit(
    <span class="k">in</span> <a href="Collision.html">Collision</a> collision)</code></pre></div>

<p>Runs when a solid contact ends, with a zero point and normal. If you turn on Is Trigger while the bodies still touch, <code><a href="ScriptBehaviour.html#function-oncollisionexit">OnCollisionExit</a></code> runs before <code><a href="ScriptBehaviour.html#function-ontriggerenter">OnTriggerEnter</a></code>. Falling asleep also ends the contact, and waking starts it again. If the other entity was destroyed, check Other.IsAlive before using it. With many contacts the exit can arrive late. A pair that touches again before its exit arrives counts as one contact, with no second <code><a href="ScriptBehaviour.html#function-oncollisionenter">OnCollisionEnter</a></code>. When a child's solid collider joins a parent's body, only scripts on the entity with the <code><a href="Rigidbody.html">Rigidbody</a></code> receive this for that side of the contact. Move the handler there to keep receiving it.</p>

#### `OnCollisionStay` {#function-oncollisionstay}

<div class="function-declaration" id="function-oncollisionstay-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnCollisionStay(
    <span class="k">in</span> <a href="Collision.html">Collision</a> collision)</code></pre></div>

<p>Runs every fixed step a solid contact persists after <code><a href="ScriptBehaviour.html#function-oncollisionenter">OnCollisionEnter</a></code>, with the contact's current point and normal and an impulse of 0. A pair whose bodies fall asleep reports <code><a href="ScriptBehaviour.html#function-oncollisionexit">OnCollisionExit</a></code> instead (and <code><a href="ScriptBehaviour.html#function-oncollisionenter">OnCollisionEnter</a></code> when one wakes). The engine converts these contacts only while some loaded script overrides this method. When a child's solid collider joins a parent's body, only scripts on the entity with the <code><a href="Rigidbody.html">Rigidbody</a></code> receive this for that side of the contact. Move the handler there to keep receiving it.</p>

#### `OnCreate` {#function-oncreate}

<div class="function-declaration" id="function-oncreate-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnCreate()</code></pre></div>

<p>Runs once per entity lifetime, when the instance is created. A hot reload of the game assembly recreates the instance without running <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> again (<code><a href="ScriptBehaviour.html#function-onreload">OnReload</a></code> runs instead; <code><a href="ScriptBehaviour.html#function-onstart">OnStart</a></code> does not run again either), so a one-shot effect started here does not replay; an instance whose creation was still queued at the reload runs <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> on the new assembly. The entity can already carry the component when <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> runs: on a copy made by <code><a href="Entity.html#function-duplicate">Entity.Duplicate</a></code>, or on a prefab or scene instance authored with it. So an <code><a href="ScriptBehaviour.html#function-addcomponent">AddComponent</a></code> here checks <code><a href="ScriptBehaviour.html#function-hascomponent">HasComponent</a></code> first: adding one the entity already has throws, and an exception in <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> disables every callback of the instance until the next reload. An <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> that threw did not complete: that reload (once the code is fixed) runs <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> once more instead of <code><a href="ScriptBehaviour.html#function-onreload">OnReload</a></code>, and then <code><a href="ScriptBehaviour.html#function-onstart">OnStart</a></code>, which the disabled instance never ran.</p>

#### `OnDestroy` {#function-ondestroy}

<div class="function-declaration" id="function-ondestroy-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnDestroy()</code></pre></div>

<p>Runs once when the script is destroyed (its entity destroyed, the script removed, Play stopped, the scene unloaded), after <code><a href="ScriptBehaviour.html#function-ondisable">OnDisable</a></code> when the script was active. <code><a href="Entity.html#function-destroy">Entity.Destroy()</a></code> keeps the entity alive for it; an entity native code destroyed directly is already gone. A hot reload recreates the instance without it.</p>

#### `OnDisable` {#function-ondisable}

<div class="function-declaration" id="function-ondisable-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnDisable()</code></pre></div>

<p>Runs when the script becomes inactive (its entity, or an ancestor, was disabled) at the end of the phase that disabled it, the point where a <code><a href="ScriptBehaviour.html#function-destroy">Destroy</a></code> takes effect, not inside the setter: the rest of that phase still runs the entity's scripts. A change made outside a phase takes effect at the same points as for <code><a href="ScriptBehaviour.html#function-onenable">OnEnable</a></code>. Until <code><a href="ScriptBehaviour.html#function-onenable">OnEnable</a></code> the script gets no <code><a href="ScriptBehaviour.html#function-onfixedupdate">OnFixedUpdate</a></code>, <code><a href="ScriptBehaviour.html#function-onupdate">OnUpdate</a></code>, <code><a href="ScriptBehaviour.html#function-onlateupdate">OnLateUpdate</a></code> or collision callback. It also runs before <code><a href="ScriptBehaviour.html#function-ondestroy">OnDestroy</a></code> when an active script is destroyed (not on a hot reload). Three consecutive exceptions disable only this callback.</p>

#### `OnEnable` {#function-onenable}

<div class="function-declaration" id="function-onenable-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnEnable()</code></pre></div>

<p>Runs when the script becomes active: right after <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> when the entity is active then, and each time the entity becomes active again (it, or the ancestor that disabled it, is enabled), before <code><a href="ScriptBehaviour.html#function-onstart">OnStart</a></code> when that never ran. The change takes effect at the end of the phase that made it; one made outside a phase takes effect at whichever comes first of the frame's begin or end flush, the start of the next phase or collision dispatch, and the point before a hot reload, where it runs on the old instance, or before an edit of the entity's scripts (in those flushes no phase runs, so a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> opened here is refused). Not after <code><a href="ScriptBehaviour.html#function-onreload">OnReload</a></code>: a recreated instance keeps its state. Three consecutive exceptions disable only this callback.</p>

#### `OnFixedUpdate` {#function-onfixedupdate}

<div class="function-declaration" id="function-onfixedupdate-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnFixedUpdate(
    <span class="k">float</span> fixedDeltaTime)</code></pre></div>

#### `OnLateUpdate` {#function-onlateupdate}

<div class="function-declaration" id="function-onlateupdate-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnLateUpdate(
    <span class="k">float</span> deltaTime)</code></pre></div>

#### `OnReload` {#function-onreload}

<div class="function-declaration" id="function-onreload-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnReload()</code></pre></div>

<p>Runs on each instance a hot reload of the game assembly recreated, in place of <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code>, when its <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> completed (one whose <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> threw runs <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> again instead): after the serialised fields were restored and before the next phase. Scripts read into an entity from JSON saved after <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code> returned, such as a play-mode snapshot, start the same way. Changing a value of a running script does not recreate it. The reload runs no script phase, so a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> begun here is refused. Private and [NonSerialized] state starts from its initialisers, so this is the place to rebuild caches; the entity kept its components. An exception here disables every callback of the instance until the next reload, like one in <code><a href="ScriptBehaviour.html#function-oncreate">OnCreate</a></code>.</p>

#### `OnStart` {#function-onstart}

<div class="function-declaration" id="function-onstart-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnStart()</code></pre></div>

<p>Runs once before the first <code><a href="ScriptBehaviour.html#function-onfixedupdate">OnFixedUpdate</a></code> or <code><a href="ScriptBehaviour.html#function-onupdate">OnUpdate</a></code> of the instance, after <code><a href="ScriptBehaviour.html#function-onenable">OnEnable</a></code>. An instance created on an inactive entity runs it after its first activation instead.</p>

#### `OnTriggerEnter` {#function-ontriggerenter}

<div class="function-declaration" id="function-ontriggerenter-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnTriggerEnter(
    <a href="Entity.html">Entity</a> other)</code></pre></div>

<p>Runs when two bodies start to overlap and at least one is a trigger. If a solid contact becomes a trigger overlap, <code><a href="ScriptBehaviour.html#function-oncollisionexit">OnCollisionExit</a></code> runs first. With many contacts the enter can arrive a step or more late.</p>

#### `OnTriggerExit` {#function-ontriggerexit}

<div class="function-declaration" id="function-ontriggerexit-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnTriggerExit(
    <a href="Entity.html">Entity</a> other)</code></pre></div>

<p>Runs when an overlap <code><a href="ScriptBehaviour.html#function-ontriggerenter">OnTriggerEnter</a></code> reported ends, with the other entity, also when the other entity is destroyed (check other.IsAlive before using it). A static trigger keeps a body that falls asleep inside it until the body leaves.</p>

#### `OnTriggerStay` {#function-ontriggerstay}

<div class="function-declaration" id="function-ontriggerstay-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnTriggerStay(
    <a href="Entity.html">Entity</a> other)</code></pre></div>

<p>Runs once per fixed step while an overlap continues after <code><a href="ScriptBehaviour.html#function-ontriggerenter">OnTriggerEnter</a></code>, including a sleeping body inside a static trigger. Skips the entry step and stops when the overlap ends or becomes solid, even if <code><a href="ScriptBehaviour.html#function-ontriggerexit">OnTriggerExit</a></code> arrives late. Trigger stays have their own limit per step, so some can be skipped.</p>

#### `OnUpdate` {#function-onupdate}

<div class="function-declaration" id="function-onupdate-1"><pre><code><span class="k">protected</span> <span class="k">virtual</span> <span class="k">void</span> OnUpdate(
    <span class="k">float</span> deltaTime)</code></pre></div>
