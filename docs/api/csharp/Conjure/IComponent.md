---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# IComponent
<!-- doc-template:csharp-type -->

|---|---|
| Type | Interface |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Optional marker for component structs used with the typed entity API. Any unmanaged struct marked [<code><a href="NativeComponentAttribute.html">NativeComponent</a></code>] or [<code><a href="EcsComponentAttribute.html">EcsComponent</a></code>] works; the interface only documents intent.</p>

## Syntax

```csharp
public interface IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Implemented By

<details><summary>Types that implement this interface</summary><ul><li><code><a href="../Conjure.Components/AudioListenerData.html">AudioListenerData</a></code></li><li><code><a href="../Conjure.Components/AudioSourceData.html">AudioSourceData</a></code></li><li><code><a href="../Conjure.Components/BoxColliderData.html">BoxColliderData</a></code></li><li><code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code></li><li><code><a href="../Conjure.Components/CapsuleColliderData.html">CapsuleColliderData</a></code></li><li><code><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a></code></li><li><code><a href="../Conjure.Components/ConvexColliderData.html">ConvexColliderData</a></code></li><li><code><a href="../Conjure.Components/Disabled.html">Disabled</a></code></li><li><code><a href="../Conjure.Components/EntityGuid.html">EntityGuid</a></code></li><li><code><a href="../Conjure.Components/Inactive.html">Inactive</a></code></li><li><code><a href="../Conjure.Components/InterpolatedTransform.html">InterpolatedTransform</a></code></li><li><code><a href="../Conjure.Components/JointData.html">JointData</a></code></li><li><code><a href="../Conjure.Components/Layer.html">Layer</a></code></li><li><code><a href="../Conjure.Components/Light.html">Light</a></code></li><li><code><a href="../Conjure.Components/LineData.html">LineData</a></code></li><li><code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code></li><li><code><a href="../Conjure.Components/MeshColliderData.html">MeshColliderData</a></code></li><li><code><a href="../Conjure.Components/MovingPlatformData.html">MovingPlatformData</a></code></li><li><code><a href="../Conjure.Components/Name.html">Name</a></code></li><li><code><a href="../Conjure.Components/Parent.html">Parent</a></code></li><li><code><a href="../Conjure.Components/ParticleEmitter.html">ParticleEmitter</a></code></li><li><code><a href="../Conjure.Components/PhysicsMaterialData.html">PhysicsMaterialData</a></code></li><li><code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code></li><li><code><a href="../Conjure.Components/PostProcessVolumeData.html">PostProcessVolumeData</a></code></li><li><code><a href="../Conjure.Components/PrefabInstance.html">PrefabInstance</a></code></li><li><code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code></li><li><code><a href="../Conjure.Components/RigidBodyData.html">RigidBodyData</a></code></li><li><code><a href="../Conjure.Components/Skylight.html">Skylight</a></code></li><li><code><a href="../Conjure.Components/SphereColliderData.html">SphereColliderData</a></code></li><li><code><a href="../Conjure.Components/Sprite.html">Sprite</a></code></li><li><code><a href="../Conjure.Components/SpriteAnimationData.html">SpriteAnimationData</a></code></li><li><code><a href="../Conjure.Components/Tag.html">Tag</a></code></li><li><code><a href="../Conjure.Components/TrailData.html">TrailData</a></code></li><li><code><a href="../Conjure.Components/TransformDirty.html">TransformDirty</a></code></li><li><code><a href="../Conjure.Components/WorldTransform.html">WorldTransform</a></code></li></ul></details>
