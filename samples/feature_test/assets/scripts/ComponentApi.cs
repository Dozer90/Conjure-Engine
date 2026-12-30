using System;
using System.Numerics;
using System.Runtime.InteropServices;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On ComponentAccessor: frame 5 takes every native component mirror of Conjure.Managed, and the sample's own
/// ParticleMotion, through the typed component API on a bare scratch entity of its own (Has, Add, Get, Set, Get,
/// Remove, Has; component_has, component_add, component_get, component_set, component_remove), one check per type,
/// and destroys the entity again. The scene-maintained types (Parent, the transform companions, the hierarchy tags,
/// Guid, PrefabInstance) are added and removed raw on purpose: the scene repairs the raw parent edit with a WARN.
/// Frame 5 also writes an audio source whose clip reference (Clip, beep.ogg in the scene) native binds
/// (asset_ref_bind). ParticleMotion stays present in the world on ParticleSpawner's particles.
/// </summary>
public sealed class ComponentApi : FeatureScript
{
    private const int ReportFrame = 5;

    public AssetRef<AudioClipAsset> Clip;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame != ReportFrame)
        {
            return;
        }
        bool wasEnabled = Enabled;
        Enabled = wasEnabled;
        ReportMirrors();
        ReportAssetBind();
    }

    private static void ReportMirrors()
    {
        TransformData moved = TransformData.Identity;
        moved.Position = new Vector3(1.0f, 2.0f, 3.0f);

        LocalTransform local = LocalTransform.Identity;
        local.Position = moved.Position;
        RoundTrip("LocalTransform", LocalTransform.Identity, local);
        RoundTrip("WorldTransform", new WorldTransform { Matrix = Matrix4x4.Identity },
            new WorldTransform { Matrix = Matrix4x4.CreateTranslation(moved.Position) });
        RoundTrip("InterpolatedTransform",
            new InterpolatedTransform { Previous = TransformData.Identity, Current = TransformData.Identity },
            new InterpolatedTransform { Previous = TransformData.Identity, Current = moved });
        RoundTrip("Parent", new Parent(), new Parent { SiblingIndex = 3 });
        RoundTrip("Name", new Name { Value = StringId.Of("ComponentApi") },
            new Name { Value = StringId.Of("Renamed") });
        RoundTrip("Tag", new Tag { Value = StringId.Of("Probe") }, new Tag { Value = StringId.Of("Retagged") });
        RoundTrip("Layer", new Layer { Index = 1 }, new Layer { Index = 2 });
        RoundTrip("EntityGuid", new EntityGuid(), new EntityGuid { Value = new AssetId(1UL, 2UL) });
        RoundTrip("Disabled", new Disabled(), new Disabled());
        RoundTrip("Inactive", new Inactive(), new Inactive());
        RoundTrip("TransformDirty", new TransformDirty(), new TransformDirty());
        RoundTrip("PrefabInstance", new PrefabInstance(), new PrefabInstance());

        RigidBodyData body = RigidBodyData.Default;
        body.Mass = 2.0f;
        RoundTrip("RigidBodyData", RigidBodyData.Default, body);
        BoxColliderData box = BoxColliderData.Default;
        box.HalfExtents = new Vector3(1.0f, 2.0f, 3.0f);
        RoundTrip("BoxColliderData", BoxColliderData.Default, box);
        SphereColliderData sphere = SphereColliderData.Default;
        sphere.Radius = 2.0f;
        RoundTrip("SphereColliderData", SphereColliderData.Default, sphere);
        CapsuleColliderData capsule = CapsuleColliderData.Default;
        capsule.Radius = 0.3f;
        RoundTrip("CapsuleColliderData", CapsuleColliderData.Default, capsule);
        ConvexColliderData convex = ConvexColliderData.Default;
        convex.ConvexRadius = 0.02f;
        RoundTrip("ConvexColliderData", ConvexColliderData.Default, convex);
        RoundTrip("MeshColliderData", new MeshColliderData(), new MeshColliderData { IsTrigger = true });
        PhysicsMaterialData material = PhysicsMaterialData.Default;
        material.Friction = 0.9f;
        RoundTrip("PhysicsMaterialData", PhysicsMaterialData.Default, material);
        CharacterControllerData character = CharacterControllerData.Default;
        character.Radius = 0.4f;
        RoundTrip("CharacterControllerData", CharacterControllerData.Default, character);

        AudioSourceData source = AudioSourceData.Default;
        source.Volume = 0.3f;
        RoundTrip("AudioSourceData", AudioSourceData.Default, source);
        AudioListenerData listener = AudioListenerData.Default;
        listener.Gain = 0.5f;
        RoundTrip("AudioListenerData", AudioListenerData.Default, listener);

        Sprite sprite = Sprite.Default;
        sprite.Size = new Vector2(2.0f, 2.0f);
        RoundTrip("Sprite", Sprite.Default, sprite);
        CameraSettings camera = CameraSettings.Default;
        camera.IsMain = false;
        CameraSettings cameraChanged = camera;
        cameraChanged.Priority = 5;
        RoundTrip("CameraSettings", camera, cameraChanged);
        Light light = Light.Default;
        light.LightData.Intensity = 20.0f;
        RoundTrip("Light", Light.Default, light);
        Skylight sky = Skylight.Default;
        sky.Glow = 2f;
        sky.DayClock = true;
        sky.DayLength = 8f;
        RoundTrip("Skylight", Skylight.Default, sky);
        LineData line = LineData.Default;
        line.Points[1] = Vector3.UnitY;
        RoundTrip("LineData", LineData.Default, line);
        TrailData trail = TrailData.Default;
        trail.Lifetime = 2f;
        RoundTrip("TrailData", TrailData.Default, trail);
        FeatureCheck.Run("ComponentApi.LineAndTrail", () =>
        {
            Entity scratch = Entity.Create();
            try
            {
                scratch.AddComponent(line);
                scratch.AddComponent(trail);
                scratch.Line.SetPoints(new[] { Vector3.Zero, Vector3.UnitZ });
                scratch.Trail.Clear();
                LineData saved = scratch.GetComponent<LineData>();
                return FeatureCheck.Equal("The runtime path leaves saved points alone", saved.Points[1], Vector3.UnitY);
            }
            finally
            {
                scratch.Destroy();
            }
        });
        RenderSettingsData settings = RenderSettingsData.Default;
        settings.Priority = 3;
        RoundTrip("RenderSettingsData", RenderSettingsData.Default, settings);
        PostProcessData post = PostProcessData.Default;
        post.OverrideSsao = true;
        RoundTrip("PostProcessData", PostProcessData.Default, post);
        PostProcessVolumeData cave = PostProcessVolumeData.Default;
        cave.Shape = VolumeShape.Sphere;
        cave.Offset = new Vector3(1.0f, 0.0f, 0.0f);
        cave.OverrideExposureCompensation = true;
        cave.ExposureCompensation = -2.0f;
        RoundTrip("PostProcessVolumeData", PostProcessVolumeData.Default, cave);

        RoundTrip("ParticleMotion", new ParticleMotion(), new ParticleMotion { Age = 1.0f });
    }

    /// <summary>
    /// Reports 'ComponentApi.&lt;what&gt;': on a fresh bare entity a T is absent, present after AddComponent('added')
    /// with exactly the bytes added, holds exactly 'changed' after SetComponent, and is absent after a RemoveComponent
    /// that answers true. The entity is destroyed afterwards. A null asset reference stays unbound, so the bytes
    /// compare exactly.
    /// </summary>
    private static void RoundTrip<T>(string what, T added, T changed) where T : unmanaged
    {
        FeatureCheck.Run("ComponentApi." + what, () =>
        {
            Entity scratch = Entity.Create();
            try
            {
                bool hasBefore = scratch.HasComponent<T>();
                scratch.AddComponent(added);
                bool hasAfterAdd = scratch.HasComponent<T>();
                if (typeof(T) == typeof(CharacterControllerData))
                {
                    FeatureCheck.Run("ComponentApi.jump_before_first_step", () =>
                        FeatureCheck.Equal("TryJump without ground", scratch.CharacterController.TryJump(4f), false));
                }
                bool addedRead = SameBytes(scratch.GetComponent<T>(), added);
                scratch.SetComponent(changed);
                bool changedRead = SameBytes(scratch.GetComponent<T>(), changed);
                bool removed = scratch.RemoveComponent<T>();
                bool hasAfterRemove = scratch.HasComponent<T>();
                return FeatureCheck.All(
                    FeatureCheck.Equal("Has before Add", hasBefore, false),
                    FeatureCheck.Equal("Has after Add", hasAfterAdd, true),
                    FeatureCheck.Equal("Get after Add equals the value added", addedRead, true),
                    FeatureCheck.Equal("Get after Set equals the value set", changedRead, true),
                    FeatureCheck.Equal("Remove", removed, true),
                    FeatureCheck.Equal("Has after Remove", hasAfterRemove, false));
            }
            finally
            {
                scratch.Destroy();
            }
        });
    }

    /// <summary>
    /// Adds an audio source whose clip is Clip to a scratch entity: native binds the reference on the way in, so the
    /// component read back carries the same id, bound.
    /// </summary>
    private void ReportAssetBind()
    {
        AssetRef<AudioClipAsset> clip = Clip;
        FeatureCheck.Run("ComponentApi.asset_ref_bind", () =>
        {
            if (!clip.IsValid)
            {
                return "Clip holds no audio clip";
            }
            Entity scratch = Entity.Create();
            try
            {
                AudioSourceData source = AudioSourceData.Default;
                source.Clip = clip;
                scratch.AddComponent(source);
                scratch.SetComponentEnabled<AudioSourceData>(scratch.IsComponentEnabled<AudioSourceData>());
                AssetRef<AudioClipAsset> read = scratch.GetComponent<AudioSourceData>().Clip;
                return FeatureCheck.All(
                    FeatureCheck.Equal("clip id read back", read.Id, clip.Id),
                    FeatureCheck.Equal("clip bound", read.IsBound, true));
            }
            finally
            {
                scratch.Destroy();
            }
        });
    }

    private static bool SameBytes<T>(T left, T right) where T : unmanaged
    {
        ReadOnlySpan<byte> leftBytes = MemoryMarshal.AsBytes(new ReadOnlySpan<T>(in left));
        ReadOnlySpan<byte> rightBytes = MemoryMarshal.AsBytes(new ReadOnlySpan<T>(in right));
        return leftBytes.SequenceEqual(rightBytes);
    }
}
