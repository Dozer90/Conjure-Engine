---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Scene
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Load and unload levels and check which ones are ready. Requests take effect at the start of a later frame. A scene can take several frames to arrive. <code><a href="Scene.html#function-isloaded">IsLoaded</a></code> and <code><a href="Scene.html#function-isloadpending">IsLoadPending</a></code> both return <code>false</code> for an unknown path.</p>

## Syntax

```csharp
public static class Scene
```

<!-- doc-content:notes:start -->
## Carry An Object Between Levels

Put a music player and its children under a single root in the Hierarchy. Attach this script
to that root. When the game unloads the scene or replaces it with the next level, the same objects
and their scripts stay alive.

```csharp
using Conjure;

namespace Game;

public sealed class KeepMusic : ScriptBehaviour
{
    protected override void OnStart()
    {
        Scene.Keep(Entity);
    }
}
```

> [!WARNING]
> Reloading a level can create a second copy of a kept object. Put the music player in a start-up
> scene that runs only once, then load the playable levels without another copy. Restart the
> playable level when the player retries.

Mark a live root before the scene changes. You cannot start keeping it during unload.
Giving it a parent clears the mark. To stop keeping it,
call `Scene.Keep(Entity, false)`. If the original scene has already gone, the next replacement
removes the object. Clearing the mark in `OnDestroy` affects the next transition. Release assets
your scripts loaded once you no longer need them.
<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-activepath"><td><code class="signature"><span class="k">static</span> <span class="k">string</span> ActivePath { <span class="k">get</span>; }</code></td><td><p>The path of the active scene, Unity's meaning: the first loaded scene. That is the scene of the last non-additive load (it retires earlier scene records), or the oldest one when every load was additive. Additive loads never change it; when it is unloaded the oldest remaining scene takes over. "" when no scene is loaded; the uuid text for a scene no asset database names.</p></td></tr>
<tr id="property-entitycount"><td><code class="signature"><span class="k">static</span> <span class="k">int</span> EntityCount { <span class="k">get</span>; }</code></td><td><p>The number of live entities in the world every loaded scene shares (not only the active scene's).</p></td></tr>
<tr id="property-loadedcount"><td><code class="signature"><span class="k">static</span> <span class="k">int</span> LoadedCount { <span class="k">get</span>; }</code></td><td><p>The number of loaded scenes.</p></td></tr>
<tr id="property-structureversion"><td><code class="signature"><span class="k">static</span> <span class="k">ulong</span> StructureVersion { <span class="k">get</span>; }</code></td><td><p>A counter that changes with every hierarchy edit; equal values mean an unchanged structure.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `GetRoots` {#function-getroots}

<div class="function-declaration" id="function-getroots-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> GetRoots(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; roots)</code></pre></div>

<p>Copies up to <code>roots.Length</code> root entities in order and returns the total number of roots.</p>

#### `IsLoaded` {#function-isloaded}

<div class="function-declaration" id="function-isloaded-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsLoaded(
    <span class="k">string</span> path)</code></pre></div>

<p>True when the scene at <code>path</code> is loaded.</p>

#### `IsLoadPending` {#function-isloadpending}

<div class="function-declaration" id="function-isloadpending-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsLoadPending(
    <span class="k">string</span> path)</code></pre></div>

<p>True while a load of the scene at <code>path</code> is requested but not applied.</p>

#### `Keep` {#function-keep}

<div class="function-declaration" id="function-keep-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Keep(
    <a href="Entity.html">Entity</a> root,
    <span class="k">bool</span> keep = <span class="k">true</span>)</code></pre></div>

<p>Keeps a root and its children alive when their scene unloads or another level replaces it. Reloading a level can create a second copy of a kept object. Pass <code>false</code> to clear the mark. If the original scene has gone, the next replacement removes the object. Parenting the root also clears the mark. Mark a live root before a scene change. You can clear the mark on any live object, including during OnDestroy, when the change applies to the next unload. While an object survives, call Release for assets your scripts loaded and no longer use.</p>

#### `Load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Load(
    <span class="k">string</span> path,
    <span class="k">bool</span> additive = <span class="k">false</span>)</code></pre></div>

<p>Requests a scene by asset path. An unknown path throws <code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> straight away. The new scene replaces the loaded scenes at the start of a later frame once ready. Pass additive: <code>true</code> to keep the other scenes. If the file fails to load, the current level stays and Conjure logs the error. To wait before fading in, use the overload with an out parameter. <code><a href="Scene.html#function-isloadpending">IsLoadPending</a></code> turns <code>false</code> on failure too.</p>

<div class="function-declaration" id="function-load-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Load(
    <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="SceneAsset.html">SceneAsset</a>&gt; scene,
    <span class="k">bool</span> additive = <span class="k">false</span>)</code></pre></div>

<p>Requests a scene by asset reference. An empty reference throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> straight away. The new scene replaces the loaded scenes at the start of a later frame once ready. Pass additive: <code>true</code> to keep the other scenes. If the file fails to load, the current level stays and Conjure logs the error. <code><a href="Scene.html#function-isloadpending">IsLoadPending</a></code> turns <code>false</code> on failure too.</p>

<div class="function-declaration" id="function-load-3"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Load(
    <span class="k">string</span> path,
    <span class="k">out</span> <a href="SceneLoad.html">SceneLoad</a> request,
    <span class="k">bool</span> additive = <span class="k">false</span>)</code></pre></div>

<p>Requests a level by path and gives you its own answer. An unknown path completes immediately with an error. Check IsDone and then Error in OnUpdate. Pass additive: <code>true</code> to keep other levels.</p>

<div class="function-declaration" id="function-load-4"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Load(
    <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="SceneAsset.html">SceneAsset</a>&gt; scene,
    <span class="k">out</span> <a href="SceneLoad.html">SceneLoad</a> request,
    <span class="k">bool</span> additive = <span class="k">false</span>)</code></pre></div>

<p>Requests a level by reference and gives you its own answer. An empty reference completes immediately with an error. Pass additive: <code>true</code> to keep other levels. A request replaced or unloaded before its answer arrives reports an error even if another copy of the same level is open.</p>

#### `LoadedPath` {#function-loadedpath}

<div class="function-declaration" id="function-loadedpath-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">string</span> LoadedPath(
    <span class="k">int</span> index)</code></pre></div>

<p>The asset path of the loaded scene at <code>index</code> (<code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> beyond <code><a href="Scene.html#property-loadedcount">LoadedCount</a></code>).</p>

#### `Unload` {#function-unload}

<div class="function-declaration" id="function-unload-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Unload(
    <span class="k">string</span> path)</code></pre></div>

<p>Requests the unload of a loaded scene (<code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> for an unknown path).</p>
