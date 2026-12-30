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
| [`AudioListenerData`](AudioListenerData.md) | You hear the game from the first enabled listener. |
| [`AudioSourceData`](AudioSourceData.md) | An audio source: the Clip it plays and how (volume, pitch, looping, spatial sound and its distance attenuation). |
| [`BoxColliderData`](BoxColliderData.md) | A box collider: HalfExtents are its half-sizes in metres, placed at Offset and turned by Rotation in the entity's space. |
| [`CameraData`](CameraData.md) | A camera's projection. |
| [`CameraSettings`](CameraSettings.md) | A camera. |
| [`CapsuleColliderData`](CapsuleColliderData.md) | A capsule collider along the entity's Y axis: Radius and HalfHeight (metres) make a total height of 2 * (HalfHeight + Radius), placed at Offset and turned by Rotation. |
| [`CharacterControllerData`](CharacterControllerData.md) | A character controller: the capsule a character moves as, with its slope and step limits, and the ground report of the last physics step. |
| [`ConvexColliderData`](ConvexColliderData.md) | A convex collider: the convex hull of Mesh, a collision mesh asset, placed at Offset and turned by Rotation; ConvexRadius (metres) rounds the hull's corners. |
| [`Disabled`](Disabled.md) | A tag that switches the entity off: neither it nor any entity below it is active. |
| [`EntityGuid`](EntityGuid.md) | The entity's editor identity: an id saved with the scene, so it stays the same from one load to the next, unlike the <code><a href="../Conjure/Entity.html">Entity</a></code> id. |
| [`EntityHandle`](EntityHandle.md) | An entity reference inside a component struct: the entity's index and generation as two uints, 4-byte aligned. |
| [`Inactive`](Inactive.md) | A tag on every descendant of a disabled entity. |
| [`InterpolatedTransform`](InterpolatedTransform.md) | The world poses of the two most recent fixed steps, Previous and Current, on an entity physics moves. |
| [`JointData`](JointData.md) | A joint between two bodies, or between a body and the world. |
| [`Layer`](Layer.md) | The entity's layer, 0..31: a grouping index for scripts and the editor. |
| [`Light`](Light.md) | A light, shining from its entity; its settings are in <code><a href="LightData.html">LightData</a></code>. |
| [`LightData`](LightData.md) | A light's settings. |
| [`LineData`](LineData.md) | An unlit line. |
| [`LinePoints`](LinePoints.md) | The 64 local point slots saved with a <code><a href="../Conjure/Line.html">Line</a></code>. |
| [`LocalTransform`](LocalTransform.md) | An entity's transform relative to its parent: position, rotation (x, y, z, w) and scale. |
| [`MeshColliderData`](MeshColliderData.md) | A mesh collider: the triangles of Mesh, a collision mesh asset. |
| [`MovingPlatformData`](MovingPlatformData.md) | Helps loose objects ride this body when it starts, turns, or stops. |
| [`Name`](Name.md) | The entity's display name as a <code><a href="StringId.html">StringId</a></code>; <code><a href="../Conjure/Entity.html#property-name">Entity.Name</a></code> reads and sets its text. |
| [`NativeBool`](NativeBool.md) | A one-byte bool for component mirrors: the BOOL reflection kind with the exact size and alignment of a C++ bool, so a mirror's Marshal.SizeOf agrees with its managed size whatever the interop defaults do to System.Boolean. |
| [`Parent`](Parent.md) | The entity's parent and its place among the parent's children (SiblingIndex). |
| [`ParticleEmitter`](ParticleEmitter.md) | Sprays particles around the object's local up axis. |
| [`PhysicsMaterialData`](PhysicsMaterialData.md) | Surface properties for the entity's colliders: Friction and Restitution (bounciness). |
| [`PostProcessData`](PostProcessData.md) | The camera layer of the rendering settings, read only on an entity that carries <code><a href="CameraSettings.html">CameraSettings</a></code>. |
| [`PostProcessSettings`](PostProcessSettings.md) | Exposure, bloom and the tonemap operator. |
| [`PostProcessVolumeData`](PostProcessVolumeData.md) | Changes the picture near this object. |
| [`PrefabInstance`](PrefabInstance.md) | On the root of a prefab instance: the prefab asset it was made from. |
| [`RenderSettingsData`](RenderSettingsData.md) | The scene layer of the rendering settings, on any entity. |
| [`RigidBodyData`](RigidBodyData.md) | A rigid body: how the entity moves (<code><a href="MotionType.html">MotionType</a></code>), its mass, damping, gravity factor and speed limit. |
| [`ShadowSettings`](ShadowSettings.md) | The shadow settings every light and every view share. |
| [`Skylight`](Skylight.md) | Lights the scene with the sun and sky. |
| [`SlotKey`](SlotKey.md) | A key into one of the engine's slot tables: the slot's index and the generation the slot had when the key was issued, so a key to a reused slot is told apart. |
| [`SourceHandle`](SourceHandle.md) | The link between an audio source and its voice, owned by the engine. |
| [`SphereColliderData`](SphereColliderData.md) | A sphere collider of Radius metres, centred at Offset in the entity's space. |
| [`Sprite`](Sprite.md) | A sprite: a textured quad of Size metres (World) or pixels (<code><a href="../Conjure/Screen.html">Screen</a></code>), tinted by Colour (linear RGBA) over the UvRect (min u, min v, max u, max v in texture space; the default 0, 0, 1, 1 is the whole texture). |
| [`SpriteAnimationData`](SpriteAnimationData.md) | A pose or clip from the object's <code><a href="Sprite.html">Sprite</a></code> sheet. |
| [`SsaoSettings`](SsaoSettings.md) | Ground-truth ambient occlusion. |
| [`StringId`](StringId.md) | A 64-bit FNV-1a hash for comparing names. |
| [`Tag`](Tag.md) | The entity's gameplay tag as a <code><a href="StringId.html">StringId</a></code>; <code><a href="../Conjure/Entity.html#property-tag">Entity.Tag</a></code> reads and sets its text, and <code><a href="../Conjure/Entity.html#property-tagid">Entity.TagId</a></code> compares it fast. |
| [`TrailData`](TrailData.md) | A strip behind a moving object. |
| [`TransformDirty`](TransformDirty.md) | A tag the engine sets after structural changes and clears when it recomputes world matrices. |
| [`VoiceId`](VoiceId.md) | The id of a voice, one sound the engine is playing: its key in the engine's voice table. |
| [`WorldTransform`](WorldTransform.md) | The entity's world matrix: its local transform combined with those of all its parents. |

## Enumerations

| Enumeration | Description |
|---|---|
| [`AgxLook`](AgxLook.md) | The look of the AgX operator (<code><a href="TonemapOperator.html#member-agx">TonemapOperator.AgX</a></code> only). |
| [`AttenuationModel`](AttenuationModel.md) | How a spatial sound gets quieter with distance from the listener: not at all (None), or along an inverse, linear or exponential curve. |
| [`AudioPlaybackRequest`](AudioPlaybackRequest.md) | A playback command a script gives an audio source: Play, Stop, Pause or Resume. |
| [`CharacterFlags`](CharacterFlags.md) | Switches of a character: stick to the floor when stepping down, walk up stairs, apply gravity while not on the ground, and keep walking while an object no heavier than the character lies on its head. |
| [`ExposureMode`](ExposureMode.md) | Metered (automatic) or fixed (manual) exposure. |
| [`GroundState`](GroundState.md) | Where a character stands: on walkable ground, on ground too steep to walk, touching something that does not hold it up, or in the air. |
| [`JointBody`](JointBody.md) | Which body supplies the pivot and axis of a joint. |
| [`JointDrive`](JointDrive.md) | A free joint, a spring returning to its starting pose, or a motor driving at a set speed. |
| [`JointKind`](JointKind.md) | The motion allowed between two bodies. |
| [`LightAttenuation`](LightAttenuation.md) | How a point light fades from its inner range to the edge of its reach. |
| [`LightType`](LightType.md) | The kind of a light: Directional (parallel rays from far away, like the sun), Point (every direction from one point) or Spot (a cone from one point). |
| [`MotionType`](MotionType.md) | How a rigid body moves: Static never moves, Kinematic follows its transform or velocity and pushes dynamic bodies aside, Dynamic is simulated (forces, gravity and collisions move it). |
| [`OneWayFace`](OneWayFace.md) | Choose which local face blocks movement. |
| [`PlatformLeave`](PlatformLeave.md) | How much of the ground's speed a character keeps on a jump or a step off the edge. |
| [`ProjectionType`](ProjectionType.md) | How a camera projects the scene: Perspective, where things shrink with distance, or Orthographic, where they keep their size. |
| [`RigidBodyFlags`](RigidBodyFlags.md) | Switches of a rigid body: continuous collision for fast bodies, a kinematic body that follows its transform instead of its velocity, sleeping, starting asleep, rotation and translation locks, and gyroscopic force. |
| [`ShadowFilter`](ShadowFilter.md) | The per-light shadow filter. |
| [`SpriteSpace`](SpriteSpace.md) | Where a sprite is drawn. |
| [`TonemapOperator`](TonemapOperator.md) | The curve that maps HDR to the display. |
| [`VolumeShape`](VolumeShape.md) | The boundary where a Post Process Volume reaches full strength. |
