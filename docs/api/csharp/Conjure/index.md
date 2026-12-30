---
kind: csharp-namespace
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md)

# Conjure
<!-- doc-template:csharp-namespace -->

|---|---|
| Namespace | `Conjure` |
| Assembly | `Conjure.Managed`, `Conjure.Ui` |

<!-- doc-content:purpose:start -->
The core of scripting: entities and the scripts on them, the scene, input, time, physics, audio, cameras, rendering settings, assets, prefabs, modules and diagnostics.
<!-- doc-content:purpose:end -->

## Classes

| Class | Description |
|---|---|
| [`Application`](Application.md) | Control the running game from the main thread. |
| [`AssetTypeId<T>`](AssetTypeId-1.md) | The native asset type id of a tag, resolved once per class load (and per native handshake) through <code>asset_type_id</code>; 0 for an untyped T or before the handshake. |
| [`Audio`](Audio.md) | Mixer-level audio through the <code>audio_*</code> entries: one-shots, the master and group gains and clip durations. |
| [`CategoryAttribute`](CategoryAttribute.md) | Groups consecutive script fields under a folding heading in the Inspector. |
| [`Diagnostics`](Diagnostics.md) | Scripted diagnostics through the <code>diagnostics_*</code> entries: checks that land in the engine's check registry (the feature tests read them), debug drawing (a silent no-op without a drawer), frame statistics and the native call counters. |
| [`Diagnostics.Draw`](Diagnostics.Draw.md) | Draws in world space for this frame when <code>seconds</code> is zero or for the given number of seconds when positive. |
| [`Ease`](Ease.md) | Shape progress from 0 to 1, or take one step toward a goal. |
| [`EcsComponentAttribute`](EcsComponentAttribute.md) | Marks an unmanaged struct as a user-defined ECS component registered at assembly load. |
| [`GameWindow`](GameWindow.md) | The running game's window, on the main thread. |
| [`HideInInspectorAttribute`](HideInInspectorAttribute.md) | Hides a field from the Inspector. |
| [`Input`](Input.md) | Key codes follow GLFW numbering. |
| [`Input.Inject`](Input.Inject.md) | Synthetic input (tests, replays, accessibility tools): each call feeds the platform input accumulator like a window event, so it is visible from the next frame on. |
| [`Log`](Log.md) | The engine log (category "scripting"). |
| [`Modules`](Modules.md) | The read-only, index-based view of the module registry: the engine's built-in libraries, the plugins and the game module. |
| [`Modules.Registry`](Modules.Registry.md) |  |
| [`NativeComponentAttribute`](NativeComponentAttribute.md) | Marks a blittable struct as the C# form of an engine component, named by its registered name (for example "<code>conjure.scene.local_transform</code>"). |
| [`NativeStructAttribute`](NativeStructAttribute.md) | Marks a blittable struct as the C# form of an engine struct nested inside a component, named by its registered name (for example "<code>conjure.renderer.camera_data</code>"). |
| [`Particles`](Particles.md) | Triggers bursts on objects with a Particle Emitter. |
| [`Physics`](Physics.md) | Scene queries, gravity and the layer table through the <code>physics_*</code> entries. |
| [`RangeAttribute`](RangeAttribute.md) | Limits Inspector edits to an int, long, float or double, including each entry in a list. |
| [`Rendering`](Rendering.md) | The renderer's run-time settings: one value for every view, which a game's options menu sets above the project's and the scene's. |
| [`RenderSettings`](RenderSettings.md) | The rendering settings the renderer applies, resolved now through <code>render_resolve_settings</code>: the project defaults, then per group the scene's winning <code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code> (the highest Priority among the enabled ones that override the group, a tie going to the lowest scene guid), then for Resolve(camera) the local volumes, the camera's <code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code> groups, and its <code><a href="../Conjure.Components/CameraSettings.html#field-postprocess">CameraSettings.PostProcess</a></code> switch. |
| [`Rng`](Rng.md) | One random stream for the game. |
| [`Save`](Save.md) | The game's settings and UTF-8 files. |
| [`Scene`](Scene.md) | Scene loading and the loaded set through the <code>scene_*</code> entries. |
| [`Screen`](Screen.md) | The game screen, the picture the player sees, read straight from the shared frame block (no native call): its size in pixels, written by the engine before every frame. |
| [`ScriptBehaviour`](ScriptBehaviour.md) | Base class of every script. |
| [`SerializeFieldAttribute`](SerializeFieldAttribute.md) | Serialises a private field of a <code><a href="ScriptBehaviour.html">ScriptBehaviour</a></code> (public fields are serialised by default). |
| [`Time`](Time.md) | Frame timing, read from the shared frame block. |
| [`TooltipAttribute`](TooltipAttribute.md) | Shows this text when you point at the field's label in the Inspector. |
| [`UI`](UI.md) | The game's user interface. |
| [`UiContractMismatchException`](UiContractMismatchException.md) | A generated UI facade does not match the screen it was used on (<code><a href="../Conjure.Interop/BindingStatus.html#member-contractmismatch">BindingStatus.ContractMismatch</a></code>): the screen's members changed since the facade was generated. |
| [`UiInstanceNotAliveException`](UiInstanceNotAliveException.md) | The UI instance a call names no longer exists (<code><a href="../Conjure.Interop/BindingStatus.html#member-instancenotalive">BindingStatus.InstanceNotAlive</a></code>). |
| [`UiReadOnlyException`](UiReadOnlyException.md) | A write to a UI member the writer may not change (<code><a href="../Conjure.Interop/BindingStatus.html#member-readonly">BindingStatus.ReadOnly</a></code>), such as game code setting a value the screen itself produces. |

## Structs

| Struct | Description |
|---|---|
| [`AntiAliasingSettings`](AntiAliasingSettings.md) | The anti-aliasing settings: the anti-aliasing of every view the renderer draws, <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code>'s value and the anti-aliasing group of <code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code>. |
| [`AssetId`](AssetId.md) | The 128-bit id of an asset, as two ulongs, most significant first. |
| [`AssetRef<T>`](AssetRef-1.md) | A reference to an asset of type T by id: the ASSET field kind of scripts. |
| [`AudioClipAsset`](AudioClipAsset.md) |  |
| [`AudioSource`](AudioSource.md) | The audio source facade of an entity: playback commands land in <code><a href="../Conjure.Components/AudioSourceData.html#field-playbackrequest">AudioSourceData.PlaybackRequest</a></code> and the engine's audio sync system applies them at the end of the frame; IsPlaying is what the engine wrote back last frame and never throws. |
| [`Camera`](Camera.md) | The facade of an entity's camera (<code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code>) and screen picking through the <code>camera_*</code> entries. |
| [`CharacterController`](CharacterController.md) | The character controller facade of an entity: the desired velocity and the step's ground report through <code>physics_character_*</code>, which need a <code><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a></code> on the entity (<code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>(ComponentMissing) otherwise; Data goes through <code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent and throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> instead). |
| [`Collision`](Collision.md) | One contact as delivered to OnCollisionEnter / OnCollisionExit: the other entity, the contact point, the normal pointing away from this entity and the impulse. |
| [`CollisionMeshAsset`](CollisionMeshAsset.md) | The collision mesh asset, "<code>conjure.physics.collision_mesh</code>": triangle geometry for mesh and convex colliders. |
| [`Color`](Color.md) | An RGBA colour with float channels (the COLOR field kind). |
| [`Entity`](Entity.md) | An entity handle: the packed 64-bit id (index &#124; generation &lt;&lt; 32) and nothing else. |
| [`EnvironmentAsset`](EnvironmentAsset.md) |  |
| [`FaultCounters`](FaultCounters.md) | Per-callback consecutive fault counters (one byte per ScriptCallback). |
| [`FrameStats`](FrameStats.md) | One frame's timing sample. |
| [`LayerMask`](LayerMask.md) | A set of physics layers as a 32-bit mask (bit i = layer i); the filter of the physics queries. |
| [`MaterialAsset`](MaterialAsset.md) |  |
| [`MeshAsset`](MeshAsset.md) |  |
| [`MeshRenderer`](MeshRenderer.md) | The mesh, material slots, and shadow switches of one object. |
| [`ModelAsset`](ModelAsset.md) |  |
| [`ModuleInfo`](ModuleInfo.md) | One module of the registry as the <code>modules_*</code> entries report it. |
| [`PhaseIndexSet`](PhaseIndexSet.md) | Index of the instance in each phase list (-1 when absent). |
| [`Prefab`](Prefab.md) | A prefab asset and its instantiation through the <code>prefab_*</code> entries. |
| [`PrefabAsset`](PrefabAsset.md) |  |
| [`Ray`](Ray.md) | A half-line in world space (metres): an origin and a unit direction. |
| [`RaycastHit`](RaycastHit.md) | One hit of a physics query. |
| [`ResolvedRenderSettings`](ResolvedRenderSettings.md) | The rendering settings of the project, scene, volume, and camera layers, with each group's source and whether the scene layer's choice of that group was a tie. |
| [`Rigidbody`](Rigidbody.md) | The rigid body facade of an entity: velocities, forces and kinematic moves through the <code>physics_*</code> entries, which need a <code><a href="../Conjure.Components/RigidBodyData.html">RigidBodyData</a></code> on the entity (<code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>(ComponentMissing) otherwise; Data goes through <code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent and throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> instead) and a physics world (<code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> when physics is off). |
| [`SceneAsset`](SceneAsset.md) |  |
| [`SpriteAnimation`](SpriteAnimation.md) | Plays the named clips on an entity's sprite sheet. |
| [`TextureAsset`](TextureAsset.md) |  |
| [`Timer`](Timer.md) | A call scheduled by a script with After or Every. |
| [`Transform`](Transform.md) | The transform facade of an entity: the local pose through <code>transform_get_local</code> / <code>set_local</code>, the world pose through <code>transform_get_world</code> / <code>set_world</code> (composed up the parent chain by native) and the hierarchy edits of <code>transform_set_parent_ex</code>. |
| [`TransformData`](TransformData.md) | A pose: position, rotation as x,y,z,w, scale. |
| [`UiEvent<TArgs>`](UiEvent-1.md) | One event of one UI instance, as a generated facade exposes it (hud.PauseClicked). |
| [`UiEventInfo`](UiEventInfo.md) | What every UI event handler receives about the occurrence: the instance that raised it, the player and how it came about. |
| [`UiInstance`](UiInstance.md) | A game UI instance: the packed 64-bit handle (index &#124; generation &lt;&lt; 32) and nothing else. |
| [`UiInstances`](UiInstances.md) | The registered instances of the game's UI, reached as <code><a href="UI.html#property-instances">UI.Instances</a></code>. |
| [`UiSubscription`](UiSubscription.md) | The token of one UI event subscription. |

## Interfaces

| Interface | Description |
|---|---|
| [`IAssetRef`](IAssetRef.md) | Untyped view of an asset reference (the field codec reads the id through it). |
| [`IAssetType`](IAssetType.md) | Tag of an asset type for <code><a href="AssetRef-1.html">AssetRef</a></code>&lt;T&gt;: an empty struct whose TypeName is the registered asset type name. |
| [`IComponent`](IComponent.md) | Optional marker for component structs used with the typed entity API. |
| [`IUiContract<T>`](IUiContract-1.md) | A UI document's contract as Game code sees it: the facade the editor generates for each document (a readonly struct over one <code><a href="UiInstance.html">UiInstance</a></code>), so the generic <code><a href="UI.html">UI</a></code> calls take any facade without boxing. |
| [`IUiEventArgs<T>`](IUiEventArgs-1.md) | The arguments of one UI event, generated nested in the facade that declares the event. |

## Enumerations

| Enumeration | Description |
|---|---|
| [`AssetLoadPriority`](AssetLoadPriority.md) | The queue position of an asynchronous <code><a href="AssetRef-1.html#function-load">AssetRef.Load</a></code> or <code><a href="Prefab.html#function-load">Prefab.Load</a></code>. |
| [`AssetState`](AssetState.md) | Lifecycle state of an asset slot: what <code><a href="AssetRef-1.html">AssetRef</a></code>&lt;T&gt;.State reports. |
| [`ButtonAction`](ButtonAction.md) | The action of an injected key, mouse or gamepad button event (<code><a href="Input.Inject.html">Input.Inject</a></code>). |
| [`CursorMode`](CursorMode.md) | The cursor mode of the main window (<code><a href="Input.html#property-cursormode">Input.CursorMode</a></code>): Normal shows the cursor, Hidden hides it over the window, <code><a href="../Conjure.Components/Disabled.html">Disabled</a></code> hides and locks it for mouse look, Captured keeps it visible but confined to the window. |
| [`EnginePhase`](EnginePhase.md) | The phases the engine runs every frame, in the order it runs them; <code><a href="FrameStats.html#function-phasems">FrameStats.PhaseMs</a></code> reports the milliseconds spent in each. |
| [`ForceMode`](ForceMode.md) | How <code><a href="Rigidbody.html#function-addforce">Rigidbody.AddForce</a></code> and AddForceAtPosition apply their vector. |
| [`GamepadAxis`](GamepadAxis.md) | Gamepad axes; triggers are reported in [0, 1]. |
| [`GamepadButton`](GamepadButton.md) | Gamepad buttons: bit index of the frame block's gamepad masks. |
| [`Key`](Key.md) | Key codes, in GLFW numbering. |
| [`ModuleKind`](ModuleKind.md) | What a module is: Engine, a built-in engine library; Plugin, any other module that is not the game; Game, the project's own module, always loaded last. |
| [`ModuleState`](ModuleState.md) | Where a module is in its life. |
| [`MouseButton`](MouseButton.md) | Mouse buttons: bit index of the frame block's mouse button masks. |
| [`PostAntiAliasing`](PostAntiAliasing.md) | The filter run on the tonemapped image of every view that post-processes. |
| [`QueryFlags`](QueryFlags.md) | What a physics query hits besides the default: without a flag a query skips trigger volumes and includes static bodies. |
| [`RenderSettingsSource`](RenderSettingsSource.md) | The layer a resolved settings group came from. |
| [`SpawnOptions`](SpawnOptions.md) | What <code><a href="Entity.html#function-spawn">Entity.Spawn</a></code> makes. |
| [`UiChangeMethod`](UiChangeMethod.md) | How a UI change or event came about, shared by Game code and UI scripts. |

## Delegates

| Delegate | Description |
|---|---|
| [`UiHandler<TArgs>`](UiHandler-1.md) | A handler of a UI event: <code>args</code> is valid only while the handler runs. |
