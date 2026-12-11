---
kind: csharp-namespace
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md)

# Conjure.Components
<!-- doc-template:csharp-namespace -->

|---|---|
| Namespace | `Conjure.Components` |
| Assembly | `Conjure.Managed` |

<!-- doc-content:purpose:start -->
The engine's components as C# structs with the engine's own layout, so a script reads and writes them directly through an entity or a component query.
<!-- doc-content:purpose:end -->

## Structs

| Struct | Description |
|---|---|
| [`AudioListenerData`](AudioListenerData.md) | Mirror of <code>audio.audio_listener</code> (8 bytes). |
| [`AudioSourceData`](AudioSourceData.md) | Mirror of <code>audio.audio_source</code> (88 bytes). |
| [`BoxColliderData`](BoxColliderData.md) | Mirror of <code>physics.box_collider</code> (44 bytes). |
| [`CameraData`](CameraData.md) | A camera's projection (the <code>conjure.renderer.camera_data</code> struct, 20 bytes). |
| [`CameraSettings`](CameraSettings.md) | Mirror of renderer.camera (32 bytes): the camera component. |
| [`CapsuleColliderData`](CapsuleColliderData.md) | Mirror of <code>physics.capsule_collider</code> (40 bytes). |
| [`CharacterControllerData`](CharacterControllerData.md) | Mirror of <code>physics.character_controller</code> (68 bytes): the capsule and the step's ground report. |
| [`ConvexColliderData`](ConvexColliderData.md) | Mirror of <code>physics.convex_collider</code> (64 bytes). |
| [`Disabled`](Disabled.md) | Mirror of the scene.disabled tag: the entity is switched off. |
| [`EntityGuid`](EntityGuid.md) | Mirror of scene.guid: the editor identity (16 bytes). |
| [`EntityHandle`](EntityHandle.md) | An entity inside a component mirror, as the engine lays it out: two u32 (index, generation) at 4-byte alignment. |
| [`Inactive`](Inactive.md) | Mirror of the scene.inactive tag: on every descendant of a disabled entity. |
| [`InterpolatedTransform`](InterpolatedTransform.md) | Mirror of <code>scene.interpolated_transform</code>: the poses of the two most recent fixed steps (80 bytes). |
| [`Layer`](Layer.md) | Mirror of scene.layer: the layer index 0..31 (1 byte). |
| [`Light`](Light.md) | Mirror of renderer.light (68 bytes): the light component. |
| [`LightData`](LightData.md) | A light's settings (the <code>conjure.renderer.light_data</code> struct, 68 bytes). |
| [`LocalTransform`](LocalTransform.md) | An entity's transform relative to its parent: position, rotation (x, y, z, w) and scale; 40 bytes. |
| [`MeshColliderData`](MeshColliderData.md) | Mirror of <code>physics.mesh_collider</code> (32 bytes). |
| [`Name`](Name.md) | Mirror of scene.name: the display name as a string id (8 bytes). |
| [`NativeBool`](NativeBool.md) | A one-byte bool for component mirrors: the BOOL reflection kind with the exact size and alignment of a C++ bool, so a mirror's Marshal.SizeOf agrees with its managed size whatever the interop defaults do to System.Boolean. |
| [`Parent`](Parent.md) | Mirror of scene.parent: the parent entity and the sibling index (12 bytes; roots carry none). |
| [`PhysicsMaterialData`](PhysicsMaterialData.md) | Mirror of <code>physics.physics_material</code> (8 bytes). |
| [`PostProcessData`](PostProcessData.md) | The camera layer of the rendering settings (the <code>conjure.renderer.post_process</code> component, 56 bytes), read only on an entity that carries <code><a href="CameraSettings.html">CameraSettings</a></code>. |
| [`PostProcessSettings`](PostProcessSettings.md) | Exposure, bloom and the tonemap operator (the <code>conjure.renderer.post_process_settings</code> struct, 36 bytes). |
| [`PrefabInstance`](PrefabInstance.md) | Mirror of <code>scene.prefab_instance</code>: on an instance root, the prefab it came from (24 bytes). |
| [`RenderSettingsData`](RenderSettingsData.md) | The scene layer of the rendering settings, on any entity (the <code>conjure.renderer.render_settings</code> component, 100 bytes). |
| [`RigidBodyData`](RigidBodyData.md) | Mirror of <code>physics.rigid_body</code> (52 bytes). |
| [`ShadowSettings`](ShadowSettings.md) | The shadow settings every light and every view share (the <code>conjure.renderer.shadow_settings</code> struct, 28 bytes). |
| [`SlotKey`](SlotKey.md) | A key into one of the engine's slot tables: the slot's index and the generation the slot had when the key was issued, so a key to a reused slot is told apart (8 bytes). |
| [`SourceHandle`](SourceHandle.md) | The link between an audio source and its voice, owned by the engine (16 bytes). |
| [`SphereColliderData`](SphereColliderData.md) | Mirror of <code>physics.sphere_collider</code> (20 bytes). |
| [`Sprite`](Sprite.md) | Mirror of renderer.sprite (72 bytes): a textured quad of Size metres (World) or pixels (<code><a href="../Conjure/Screen.html">Screen</a></code>), tinted by Colour (linear RGBA) over the UvRect (min u, min v, max u, max v in texture space; the default 0, 0, 1, 1 is the whole texture). |
| [`SsaoSettings`](SsaoSettings.md) | Ground-truth ambient occlusion (the <code>conjure.renderer.ssao_settings</code> struct, 16 bytes). |
| [`StringId`](StringId.md) | A name as the engine stores it: the FNV-1a 64 hash of the name, 8 bytes. |
| [`Tag`](Tag.md) | Mirror of scene.tag: the gameplay tag (8 bytes). |
| [`TransformDirty`](TransformDirty.md) | Mirror of the <code>scene.transform_dirty</code> tag: set by structural changes, cleared by propagation. |
| [`VoiceId`](VoiceId.md) | The id of a voice, one sound the engine is playing: its key in the engine's voice table (8 bytes). |
| [`WorldTransform`](WorldTransform.md) | Mirror of <code>scene.world_transform</code>: the propagated world matrix (read-only by convention; 64 bytes). |

## Enumerations

| Enumeration | Description |
|---|---|
| [`AgxLook`](AgxLook.md) | The look of the AgX operator (<code><a href="TonemapOperator.html#member-agx">TonemapOperator.AgX</a></code> only). |
| [`AttenuationModel`](AttenuationModel.md) | How a spatial sound gets quieter with distance from the listener: not at all (None), or along an inverse, linear or exponential curve. |
| [`AudioPlaybackRequest`](AudioPlaybackRequest.md) | A playback command a script gives an audio source: Play, Stop, Pause or Resume. |
| [`CharacterFlags`](CharacterFlags.md) | Switches of a character: stick to the floor when stepping down, walk up stairs, and apply gravity while not on the ground. |
| [`ExposureMode`](ExposureMode.md) | Metered (automatic) or fixed (manual) exposure. |
| [`GroundState`](GroundState.md) | Where a character stands: on walkable ground, on ground too steep to walk, touching something that does not hold it up, or in the air. |
| [`LightType`](LightType.md) | The kind of a light: Directional (parallel rays from far away, like the sun), Point (every direction from one point) or Spot (a cone from one point). |
| [`MotionType`](MotionType.md) | How a rigid body moves: Static never moves, Kinematic follows its transform or velocity and pushes dynamic bodies aside, Dynamic is simulated (forces, gravity and collisions move it). |
| [`ProjectionType`](ProjectionType.md) | How a camera projects the scene: Perspective, where things shrink with distance, or Orthographic, where they keep their size. |
| [`RigidBodyFlags`](RigidBodyFlags.md) | Switches of a rigid body: continuous collision for fast bodies, a kinematic body that follows its transform instead of its velocity, sleeping, starting asleep, rotation and translation locks, and gyroscopic force. |
| [`ShadowFilter`](ShadowFilter.md) | The per-light shadow filter. |
| [`SpriteSpace`](SpriteSpace.md) | Where a sprite is drawn. |
| [`TonemapOperator`](TonemapOperator.md) | The curve that maps HDR to the display. |
