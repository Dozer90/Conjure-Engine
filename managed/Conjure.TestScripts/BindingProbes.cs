using System;
using System.Collections.Generic;
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Conjure;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;
using Conjure.Runtime;

namespace Conjure.TestScripts;

// Probes of the bindings facades (docs/design/15_bindings.md 2.5, 2.6, 10), driven by
// tests/bindings/test_bindings_managed.cpp inside a headless application: every probe records what it saw in
// public fields the test reads back as JSON. Probes never let an exception escape (the guard would log an
// error the tests forbid); Catch records the exception type name instead.

internal static class ProbeSupport
{
    /// <summary>
    /// A packed id no live entity carries.
    /// </summary>
    public static readonly Entity Dead = new Entity((7UL << 32) | 123456UL);

    /// <summary>
    /// Diagnostics.CallCount, or null in a Distribution build, which keeps no counters: CallCount throws
    /// NotSupportedException there, as it documents.
    /// </summary>
    public static int? CallCountOrNull(NativeFunction function)
    {
        try
        {
            return Diagnostics.CallCount(function);
        }
        catch (NotSupportedException)
        {
            return null;
        }
    }

    /// <summary>
    /// Runs 'action' and returns the exception type name, or "none".
    /// </summary>
    public static string Catch(Action action)
    {
        try
        {
            action();
            return "none";
        }
        catch (Exception exception)
        {
            return exception.GetType().Name;
        }
    }

    /// <summary>
    /// Runs 'action' and returns "Type: message" of the exception, or "none".
    /// </summary>
    public static string CatchWithMessage(Action action)
    {
        try
        {
            action();
            return "none";
        }
        catch (Exception exception)
        {
            return exception.GetType().Name + ": " + exception.Message;
        }
    }

    /// <summary>
    /// A value in thousandths, rounded: the probes report numbers as integers so the text is the same in every
    /// culture and the native test compares it exactly.
    /// </summary>
    public static int Thousandths(float value) => (int)MathF.Round(value * 1000.0f);

    /// <summary>
    /// The values in thousandths, comma separated ("1000,0,-500").
    /// </summary>
    public static string Join(params float[] values)
    {
        string text = "";
        for (int index = 0; index < values.Length; ++index)
        {
            text += (index > 0 ? "," : "") + Thousandths(values[index]);
        }
        return text;
    }

    /// <summary>
    /// A vector as "x,y,z" in thousandths.
    /// </summary>
    public static string Axis(Vector3 value) => Join(value.X, value.Y, value.Z);
}

/// <summary>
/// Calls one entry of every facade group and records the results; the counters on the native side go up.
/// </summary>
public sealed class BindingFacadeProbe : ScriptBehaviour
{
    public string Errors = "";
    public int Ran;
    public int PositionY;
    public int ChildCount;
    public int TagMatches;
    public int Layer;
    public int WasDisabled;
    public int LoadedScenes;
    public int GravityNegative;
    public int MasterGainPercent;
    public int CursorMode;
    public int ModuleCount;
    public int SetLocalCallsSeen;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            // The facades are readonly structs: a property set needs a local copy (CS1612 on the rvalue).
            Transform transform = Transform;
            Entity self = Entity;
            transform.Position = new Vector3(0.0f, 3.0f, 0.0f);
            transform.Rotation = Quaternion.Identity;
            PositionY = (int)MathF.Round(transform.Position.Y);

            Span<Entity> children = stackalloc Entity[2];
            Conjure.Entity.CreateMany(2, children, self);
            ChildCount = transform.ChildCount;

            self.Tag = "player";
            TagMatches = self.HasTag("player") ? 1 : 0;

            self.Layer = 5;
            Layer = self.Layer;

            self.Enabled = false;
            WasDisabled = self.Enabled ? 0 : 1;
            self.Enabled = true;

            LoadedScenes = Scene.LoadedCount;
            GravityNegative = Physics.Gravity.Y < 0.0f ? 1 : 0;
            MasterGainPercent = (int)MathF.Round(Audio.MasterGain * 100.0f);

            Input.CursorMode = Conjure.CursorMode.Hidden;
            CursorMode = (int)Input.CursorMode;

            ModuleCount = Modules.Registry.Count;

            Diagnostics.Check("bindings.facade_probe", true, "every facade answered");
            SetLocalCallsSeen = ProbeSupport.CallCountOrNull(NativeFunction.TransformSetLocal) ?? -1;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Requests one jump from a frame without a fixed step or from the fixed callback itself.
/// </summary>
public sealed class BindingJumpProbe : ScriptBehaviour
{
    public int FromFixed;
    public int Accepted;
    public int Duplicate;
    public string BadSpeed = "";
    public string NonFinite = "";

    protected override void OnUpdate(float deltaTime)
    {
        if (FromFixed == 0 && Accepted == 0)
        {
            Request();
        }
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        if (FromFixed != 0 && Accepted == 0)
        {
            Request();
        }
    }

    private void Request()
    {
        CharacterController body = Entity.CharacterController;
        Accepted = body.TryJump(5f) ? 1 : -1;
        Duplicate = body.TryJump(9f) ? 1 : 0;
        BadSpeed = ProbeSupport.Catch(() => body.TryJump(0f));
        NonFinite = ProbeSupport.Catch(() => body.TryJump(float.NaN));
        body.Move(Vector3.UnitX);
    }
}

/// <summary>
/// Samples a falling body's height or its child's in each callback. The native tests compare those readings
/// with the simulation before each step and the render matrices written later in the same frame.
/// </summary>
public sealed class InterpolatedPoseProbe : ScriptBehaviour
{
    public string Errors = "";
    public int FixedUpdates;
    public int Updates;
    public int LateUpdates;
    public float FixedY;
    public float UpdateY;
    public float LateY;

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        ++FixedUpdates;
        FixedY = ReadHeight();
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        UpdateY = ReadHeight();
    }

    protected override void OnLateUpdate(float deltaTime)
    {
        ++LateUpdates;
        LateY = ReadHeight();
    }

    private float ReadHeight()
    {
        try
        {
            return Transform.Interpolated.Position.Y;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
            return 0.0f;
        }
    }
}

/// <summary>
/// Provokes one failure per status family and records the exception type each one maps to (3.4).
/// </summary>
public sealed class BindingExceptionProbe : ScriptBehaviour
{
    public string DeadEntity = "";
    public string UnknownLayer = "";
    public string UnknownScene = "";
    public string NullAsset = "";
    public string UnloadedPrefab = "";
    public string MissingComponent = "";
    public string LastErrorMessage = "";
    public int LastErrorStatus;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        Entity dead = ProbeSupport.Dead;
        DeadEntity = ProbeSupport.Catch(() => { _ = dead.Transform.Local; });
        LastErrorMessage = Diagnostics.LastError(out int status);
        LastErrorStatus = status;
        UnknownLayer = ProbeSupport.Catch(() => Physics.Layer("no_such_layer"));
        UnknownScene = ProbeSupport.Catch(() => Scene.Unload("assets://scenes/no_such_scene.scene"));
        NullAsset = ProbeSupport.Catch(() => new AssetRef<PrefabAsset>(AssetId.Null).Load());
        UnloadedPrefab = ProbeSupport.Catch(() => new Prefab(new AssetId(0x1234UL, 0x5678UL)).Instantiate());
        Entity self = Entity;
        MissingComponent = ProbeSupport.Catch(() => { _ = self.Rigidbody.LinearVelocity; });
    }
}

/// <summary>
/// Checks the engine mirrors and facade properties from a real script, including Play immediately after enabling.
/// </summary>
public sealed class SwitchFacadeProbe : ScriptBehaviour
{
    public string Errors = "";
    public int Sound;
    public int Listener;
    public int Body;
    public int Controller;
    public int View;

    protected override void OnCreate() => Errors = ProbeSupport.Catch(Exercise);

    private void Exercise()
    {
        AddComponent(AudioSourceData.Default);
        AddComponent(AudioListenerData.Default);
        AudioSource source = new AudioSource(Entity);
        source.Enabled = false;
        bool muted = !source.Enabled && source.Exists && IsComponentEnabled<AudioListenerData>();
        SetComponentEnabled<AudioListenerData>(false);
        source.Enabled = true;
        source.Play();
        Sound = muted && source.Enabled && source.Data.PlaybackRequest == AudioPlaybackRequest.Play ? 1 : 0;
        Listener = HasComponent<AudioListenerData>() && !IsComponentEnabled<AudioListenerData>() ? 1 : 0;
        SetComponentEnabled<AudioListenerData>(true);

        AddComponent(RigidBodyData.Default);
        Rigidbody body = new Rigidbody(Entity);
        body.Enabled = false;
        Body = !body.Enabled && !IsComponentEnabled<RigidBodyData>() ? 1 : 0;
        body.Enabled = true;
        RemoveComponent<RigidBodyData>();
        AddComponent(CharacterControllerData.Default);
        CharacterController controller = new CharacterController(Entity);
        controller.Enabled = false;
        Controller = !controller.Enabled && !IsComponentEnabled<CharacterControllerData>() ? 1 : 0;
        controller.Enabled = true;

        if (ComponentType<CameraSettings>.Id != 0)
        {
            AddComponent(CameraSettings.Default);
            Camera camera = new Camera(Entity);
            camera.Enabled = false;
            View = !camera.Enabled && !IsComponentEnabled<CameraSettings>() ? 1 : 0;
            camera.Enabled = true;
        }
    }
}

/// <summary>
/// Every predicate on a dead entity answers false (B11) while the setters throw EntityNotAliveException.
/// </summary>
public sealed class BindingPredicateProbe : ScriptBehaviour
{
    public int IsAlive;
    public new int Enabled;
    public int IsSleeping;
    public int IsPlaying;
    public int IsInstanceRoot;
    public int ChildCount;
    public string SetterThrew = "";
    public string EnabledSetterThrew = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        Entity dead = ProbeSupport.Dead;
        IsAlive = dead.IsAlive ? 1 : 0;
        Enabled = dead.Enabled ? 1 : 0;
        IsSleeping = dead.Rigidbody.IsSleeping ? 1 : 0;
        IsPlaying = dead.AudioSource.IsPlaying ? 1 : 0;
        IsInstanceRoot = Prefab.IsInstanceRoot(dead) ? 1 : 0;
        ChildCount = dead.ChildCount;
        SetterThrew = ProbeSupport.Catch(() =>
        {
            Transform transform = dead.Transform;
            transform.Position = Vector3.One;
        });
        EnabledSetterThrew = ProbeSupport.Catch(() => dead.Enabled = true);
    }
}

/// <summary>
/// Finds the test clip, loads it, watches it become resident, reads its duration and releases it on the
/// fifth update.
/// </summary>
public sealed class BindingAssetRefProbe : ScriptBehaviour
{
    public string Errors = "";
    public int Found;
    public int LoadedBeforeLoad;
    public int LoadedAfterFrames;
    public int TypeIdNonZero;
    public int MissingIsInvalid;
    public string IdText = "";
    public int DurationMs;
    public int Released;
    public int Updates;

    private AssetRef<AudioClipAsset> _clip;

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        try
        {
            if (Updates == 1)
            {
                _clip = AssetRef<AudioClipAsset>.Find("assets://audio/tone.wav");
                Found = _clip.IsValid ? 1 : 0;
                IdText = _clip.Id.ToString();
                LoadedBeforeLoad = _clip.IsLoaded ? 1 : 0;
                TypeIdNonZero = AssetRef<AudioClipAsset>.TypeId != 0 ? 1 : 0;
                MissingIsInvalid = AssetRef<AudioClipAsset>.Find("assets://audio/missing.wav").IsValid ? 0 : 1;
                _clip.Load();
                return;
            }
            if (Updates <= 4)
            {
                if (_clip.IsLoaded)
                {
                    LoadedAfterFrames = 1;
                    DurationMs = (int)MathF.Round(Audio.ClipDuration(_clip) * 1000.0f);
                }
                return;
            }
            if (Updates == 5)
            {
                Released = _clip.Release() ? 1 : 0;
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Checks the same id through clip, prefab and untyped references across reloads.
/// </summary>
public sealed class BindingAssetReloadProbe : ScriptBehaviour
{
    public string Path = "assets://audio/tone.wav";
    public string Error = "";
    public int State;
    public long Version;
    public int UntypedLoaded;
    public int ClipLoaded;
    public int PrefabLoaded;
    private AssetRef<AudioClipAsset> _clip;

    protected override void OnUpdate(float deltaTime)
    {
        Error = ProbeSupport.Catch(() =>
        {
            if (_clip.IsNull)
            {
                _clip = AssetRef<AudioClipAsset>.Find(Path);
            }
            AssetRef<object> untyped = new(_clip.Id);
            State = (int)untyped.State;
            Version = untyped.Version;
            UntypedLoaded = untyped.IsLoaded ? 1 : 0;
            ClipLoaded = _clip.IsLoaded ? 1 : 0;
            PrefabLoaded = new Prefab(_clip.Id).IsLoaded ? 1 : 0;
        });
    }
}

/// <summary>
/// Exercises the script helpers whose text or hashes cross the native boundary.
/// </summary>
public sealed class BindingHelperProbe : ScriptBehaviour
{
    [Tooltip("Use \"A\\B\"\nnext\u0001")]
    public string Canonical = "";
    public long High;
    public long Low;
    public string Upper = "";
    public string Compact = "";
    public int Refusals;
    public string ShortHash = "";
    public string LongHash = "";

    protected override void OnUpdate(float deltaTime)
    {
        const string Id = "01234567-89ab-cdef-ba98-76543210fedc";
        string compact = Id.Replace("-", "");
        if (AssetId.TryParse(Id, out AssetId parsed))
        {
            Canonical = parsed.ToString();
            High = unchecked((long)parsed.High);
            Low = unchecked((long)parsed.Low);
        }
        Upper = Parse(Id.ToUpperInvariant());
        Compact = Parse(compact);
        Refusals = 0;
        string?[] invalidIds =
        {
            null, "", compact[1..], compact + "0", "z" + compact[1..],
            "0-123456789abcdefba9876543210fedc---", Id.Replace("-89ab", "89ab"), compact[..31] + "-"
        };
        foreach (string? invalid in invalidIds)
        {
            if (!AssetId.TryParse(invalid, out AssetId result) && result.IsNull)
            {
                ++Refusals;
            }
        }

        const string Text = "Café風🎮";
        ShortHash = NameHash.Fnv1a64(Text).ToString("x16", CultureInfo.InvariantCulture);
        // 252 UTF-16 code units, but 257 UTF-8 bytes. Only the byte count crosses the stack buffer limit.
        LongHash = NameHash.Fnv1a64(new string('x', 245) + Text).ToString("x16", CultureInfo.InvariantCulture);
    }

    private static string Parse(string text) => AssetId.TryParse(text, out AssetId id) ? id.ToString() : "";
}

/// <summary>Drive the same sun through a copy, a writable query and repeated frame updates.</summary>
public sealed class SkylightProbe : ScriptBehaviour
{
    public int Defaults;
    public int OffWrite;
    public int Bounded;
    public int Clock;
    public int Frames;
    public long Bytes;

    protected override void OnStart()
    {
        Skylight sky = Skylight.Default;
        Defaults = GetComponent<Skylight>().Equals(sky) ? 1 : 0;
        SetComponentEnabled<Skylight>(false);
        sky.SunSize = 2f;
        sky.Glow = 5f;
        sky.Colour = new Vector3(0.5f);
        sky.Strength = 1.25f;
        sky.Shadows = false;
        sky.Air = 2f;
        sky.Haze = 3f;
        sky.Ozone = 4f;
        sky.GroundColour = new Vector3(0.4f);
        sky.HorizonOffset = -2f;
        sky.PlanetRadius = 3000f;
        sky.NightColour = new Vector3(0.8f);
        sky.NightStrength = 0.5f;
        sky.DayClock = true;
        sky.DayLength = 15f;
        SetComponent(sky);
        OffWrite = !IsComponentEnabled<Skylight>() && GetComponent<Skylight>().Equals(sky) ? 1 : 0;
        SetComponentEnabled<Skylight>(true);
        using (ComponentQuery query = ComponentQuery.Begin<Skylight>())
        {
            while (query.NextChunk(out ChunkView chunk))
            {
                Span<Skylight> skies = chunk.Get<Skylight>(0);
                for (int index = 0; index < chunk.Count; ++index)
                {
                    skies[index].Colour = new Vector3(-1f, float.NaN, 0.25f);
                    skies[index].DayLength = 0f;
                    skies[index].Glow = 20f;
                    skies[index].Strength = float.PositiveInfinity;
                }
            }
        }
        sky = GetComponent<Skylight>();
        Bounded = sky.Colour == new Vector3(0f, 1f, 0.25f) && sky.DayLength == 0.1f && sky.Glow == 10f
            && sky.Strength == Skylight.Default.Strength ? 1 : 0;
        sky.DayClock = false;
        SetComponent(sky);
        Skylight.SetTimeOfDay(Transform, 9f);
        Skylight.SetTimeOfDay(Transform, float.NaN);
        Clock = MathF.Abs(Skylight.GetTimeOfDay(Transform) - 9f) < 0.0001f && Transform.Up.Z < -0.7f ? 1 : 0;
        Paint(0.5f);
        _ = GC.GetAllocatedBytesForCurrentThread();
    }

    private void Paint(float value)
    {
        Transform sun = Transform;
        sun.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitX, value);
        Skylight sky = GetComponent<Skylight>();
        sky.Glow = value;
        sky.Air = value;
        sky.Haze = value;
        sky.Strength = value;
        sky.DayClock = Frames is >= 1 and <= 6;
        sky.Colour = new Vector3(value);
        SetComponent(sky);
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Frames;
        // One scaled tick between adjacent script calls, starting from the last script write.
        if (Frames is >= 3 and <= 7)
        {
            float previous = (Frames & 1) == 0 ? 0.25f : 0.75f;
            float expected = 12f + previous * (12f / MathF.PI) + deltaTime * 4f;
            Clock &= MathF.Abs(Skylight.GetTimeOfDay(Transform) - expected) < 0.0001f ? 1 : 0;
        }
        long before = GC.GetAllocatedBytesForCurrentThread();
        Paint((Frames & 1) == 1 ? 0.25f : 0.75f);
        Bytes += GC.GetAllocatedBytesForCurrentThread() - before;
    }
}

/// <summary>Switch skies in Update, first immediately and then inside a query.</summary>
public sealed class SkylightSwitchProbe : ScriptBehaviour
{
    public int Frames;
    public int Both;
    public int Deferred;
    public int Restored;

    protected override void OnUpdate(float deltaTime)
    {
        Entity night = Conjure.Entity.Find("Night");
        ++Frames;
        if (Frames == 1)
        {
            night.SetComponentEnabled<Skylight>(true);
            Both = IsComponentEnabled<Skylight>() && night.IsComponentEnabled<Skylight>() ? 1 : 0;
            SetComponentEnabled<Skylight>(false);
        }
        else if (Frames == 2)
        {
            using (ComponentQuery query = ComponentQuery.Begin<Skylight>())
            {
                SetComponentEnabled<Skylight>(true);
                night.SetComponentEnabled<Skylight>(false);
                Deferred = !IsComponentEnabled<Skylight>() && night.IsComponentEnabled<Skylight>() ? 1 : 0;
            }
            Restored = IsComponentEnabled<Skylight>() && !night.IsComponentEnabled<Skylight>() ? 1 : 0;
        }
    }
}

/// <summary>
/// Resolves every [NativeComponent] mirror against the native registry (layout hash included), reads the
/// entity's LocalTransform, adds a RigidBodyData and round-trips a Sprite: AddComponent writes the bytes the native
/// test reads, GetComponent reads them back (SpriteRead lists what it saw).
/// </summary>
public sealed class BindingMirrorProbe : ScriptBehaviour
{
    public int Total;
    public int Resolved;
    public string Unresolved = "";
    public int LocalTransformRead;
    public int RigidBodyAdded;
    public int PlatformDefaults;
    public string SpriteRead = "";
    public int CameraExists = -1;
    public string MainRay = "";
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        Check<LocalTransform>();
        Check<WorldTransform>();
        Check<InterpolatedTransform>();
        Check<Parent>();
        Check<Name>();
        Check<Tag>();
        Check<Layer>();
        Check<EntityGuid>();
        Check<Disabled>();
        Check<TransformDirty>();
        Check<PrefabInstance>();
        Check<RigidBodyData>();
        Check<BoxColliderData>();
        Check<SphereColliderData>();
        Check<CapsuleColliderData>();
        Check<ConvexColliderData>();
        Check<MeshColliderData>();
        Check<PhysicsMaterialData>();
        Check<CharacterControllerData>();
        Check<JointData>();
        Check<MovingPlatformData>();
        CharacterControllerData controller = CharacterControllerData.Default;
        PlatformDefaults = controller.RideMovingGround
            && controller.WhenLeavingAPlatform == PlatformLeave.KeepSidewaysSpeed ? 1 : 0;
        Check<AudioSourceData>();
        Check<AudioListenerData>();
        Check<Inactive>();
        Check<Sprite>();
        Check<CameraSettings>();
        Check<Light>();
        Check<Skylight>();
        Check<LineData>();
        Check<TrailData>();
        Check<RenderSettingsData>();
        Check<PostProcessData>();
        Check<PostProcessVolumeData>();
        Check<SpriteAnimationData>();
        Check<ParticleEmitter>();
        LocalTransformRead = HasComponent<LocalTransform>() && GetComponent<LocalTransform>().Scale == Vector3.One ? 1 : 0;
        RigidBodyData body = RigidBodyData.Default;
        body.MotionType = MotionType.Static;
        Entity.AddComponent(in body);
        RigidBodyAdded = HasComponent<RigidBodyData>() ? 1 : 0;
        // No entity carries a camera here; without the renderer Exists stays false and picking is not supported.
        CameraExists = new Camera(Entity).Exists ? 1 : 0;
        MainRay = ProbeSupport.Catch(() => Camera.Main.ScreenPointToRay(Vector2.Zero, out _));
        try
        {
            RoundTripSprite();
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void RoundTripSprite()
    {
        Sprite sprite = Sprite.Default;
        sprite.UvRect = new Vector4(0.125f, 0.25f, 0.5f, 0.75f); // min u, min v, max u, max v
        sprite.Colour = new Vector4(1.0f, 0.5f, 0.25f, 0.75f);
        sprite.Size = new Vector2(2.0f, 3.0f);
        sprite.Space = SpriteSpace.Screen;
        sprite.Layer = -2;
        sprite.Order = 7;
        Entity.AddComponent(in sprite);
        Sprite read = GetComponent<Sprite>();
        SpriteRead = ProbeSupport.Join(read.UvRect.X, read.UvRect.Y, read.UvRect.Z, read.UvRect.W) + " " +
            ProbeSupport.Join(read.Colour.X, read.Colour.Y, read.Colour.Z, read.Colour.W) + " " +
            ProbeSupport.Join(read.Size.X, read.Size.Y) + " " + read.Space + " " + read.Layer + " " + read.Order + " " +
            (read.Texture.IsNull ? "untextured" : "textured");
    }

    private void Check<T>() where T : unmanaged
    {
        ++Total;
        if (ComponentType<T>.Id != 0)
        {
            ++Resolved;
            return;
        }
        Unresolved += typeof(T).Name + " ";
    }
}

/// <summary>
/// Adds the renderer defaults to the entities the native test passes in for comparison with native components.
/// </summary>
public sealed class MirrorDefaultsProbe : ScriptBehaviour
{
    public Entity SpriteEntity;
    public Entity CameraEntity;
    public Entity LightEntity;
    public Entity EmitterEntity;
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            SpriteEntity.AddComponent(Sprite.Default);
            CameraEntity.AddComponent(CameraSettings.Default);
            LightEntity.AddComponent(Light.Default);
            EmitterEntity.AddComponent(ParticleEmitter.Default);
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>Queue two bursts behind creation and record when the target becomes live.</summary>
public sealed class ReservedParticleProbe : ScriptBehaviour
{
    public int During = -1;
    public int Live = -1;
    public string Invalid = "";
    public string Result = "";

    protected override void OnUpdate(float deltaTime)
    {
        if (Result.Length == 0)
        {
            Result = ProbeSupport.Catch(MakeEmitter);
        }
    }

    private void MakeEmitter()
    {
        Entity target;
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            target = Conjure.Entity.Create("NewEmitter");
            ParticleEmitter settings = ParticleEmitter.Default;
            settings.Rate = 0.0f;
            target.AddComponent(settings);
            During = target.IsAlive ? 1 : 0;
            Invalid = ProbeSupport.Catch(() => Particles.Emit(target, 0));
            Particles.Emit(target, 2);
            Particles.Emit(target, 3);
        }
        Live = target.IsAlive ? 1 : 0;
    }
}

/// <summary>Record each result, including the stale object after its destruction has settled.</summary>
public sealed class ParticleEmitProbe : ScriptBehaviour
{
    public string Zero = "";
    public string TooMany = "";
    public string Missing = "";
    public string Gone = "";
    public string Sent = "";
    private Entity _bare;

    protected override void OnUpdate(float deltaTime)
    {
        if (Sent.Length == 0)
        {
            _bare = Conjure.Entity.Create("NoEmitter");
            Zero = ProbeSupport.Catch(() => Particles.Emit(Entity, 0));
            TooMany = ProbeSupport.Catch(() => Particles.Emit(Entity, 4097));
            Missing = ProbeSupport.Catch(() => Particles.Emit(_bare, 1));
            _bare.Destroy();
            Sent = ProbeSupport.Catch(() => Particles.Emit(Entity, 7));
        }
        else if (Gone.Length == 0)
        {
            Gone = ProbeSupport.Catch(() => Particles.Emit(_bare, 1));
        }
    }
}

/// <summary>Replace a saved path for one frame and clear the moving object's existing trail.</summary>
public sealed class RibbonProbe : ScriptBehaviour
{
    public string Error = "";
    public string Oversize = "";
    public string NotFinite = "";
    public int Stopped;
    public int Saved;
    public int Warm;
    private int _frame;

    protected override void OnUpdate(float deltaTime)
    {
        try
        {
            Trail trail = Entity.Trail;
            if (++_frame == 1)
            {
                LineData line = LineData.Default;
                line.PointCount = 64;
                for (int i = 0; i < 64; ++i)
                {
                    line.Points[i] = new Vector3(0, i, 0);
                }
                SetComponent(line);
                Vector3[] path = new Vector3[1024];
                for (int i = 0; i < path.Length; ++i)
                {
                    path[i] = new Vector3(i, 2, 3);
                }
                Entity.Line.SetPoints(path);
                long before = GC.GetAllocatedBytesForCurrentThread();
                Entity.Line.SetPoints(path);
                Warm = GC.GetAllocatedBytesForCurrentThread() == before ? 1 : 0;
                Oversize = ProbeSupport.CatchWithMessage(() => Entity.Line.SetPoints(new Vector3[1025]));
                path[0].Z = float.NaN;
                NotFinite = ProbeSupport.Catch(() => Entity.Line.SetPoints(path));
                LineData saved = GetComponent<LineData>();
                Saved = saved.PointCount == 64 && saved.Points[63].Y == 63 ? 1 : 0;
                trail.Emitting = false;
                Stopped = trail.Emitting ? 0 : 1;
                trail.Clear();
            }
            else if (_frame == 2)
            {
                Entity.Line.SetPoints(ReadOnlySpan<Vector3>.Empty);
                trail.Emitting = true;
            }
        }
        catch (Exception exception)
        {
            Error = exception.ToString();
        }
    }
}

/// <summary>
/// A deliberately wrong mirror of conjure.renderer.camera_data for NativeStructHashProbe only: the near and far
/// planes are swapped, the same size and kinds, so the size check and a component lookup (which hashes only the
/// top-level fields of the camera component) cannot see it. Nothing else uses it.
/// </summary>
[NativeStruct("conjure.renderer.camera_data")]
[StructLayout(LayoutKind.Sequential)]
public struct DriftedCameraData
{
    public ProjectionType Projection;
    public float VerticalFovRadians;
    public float OrthographicHeight;
    public float FarPlane;
    public float NearPlane;
}

/// <summary>
/// Hashes every [NativeStruct] mirror with LayoutHash.ComputeFor so the native test can compare each with
/// type_info::layout_hash() of the registered struct (the check the runtime does not make for nested structs).
/// Shipped lists the mirrors of Conjure.Managed and Drifted those of this assembly (DriftedCameraData), both as
/// "name=hash;" with the hash in 16 lower-case hex digits, sorted by type name.
/// </summary>
public sealed class NativeStructHashProbe : ScriptBehaviour
{
    public string Shipped = "";
    public string Drifted = "";
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Shipped = Hashes(typeof(NativeStructAttribute).Assembly);
            Drifted = Hashes(typeof(NativeStructHashProbe).Assembly);
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private static string Hashes(Assembly assembly)
    {
        List<Type> mirrors = new List<Type>();
        foreach (Type type in assembly.GetTypes())
        {
            if (type.IsDefined(typeof(NativeStructAttribute), false))
            {
                mirrors.Add(type);
            }
        }
        mirrors.Sort((left, right) => string.CompareOrdinal(left.FullName, right.FullName));
        string text = "";
        foreach (Type mirror in mirrors)
        {
            NativeStructAttribute attribute = mirror.GetCustomAttribute<NativeStructAttribute>()!;
            ulong hash = LayoutHash.ComputeFor(mirror);
            text += attribute.RegisteredName + "=" + hash.ToString("x16", CultureInfo.InvariantCulture) + ";";
        }
        return text;
    }
}

/// <summary>
/// Adds an AudioSourceData whose Clip is an AssetRef: AddComponent binds the slot before the bytes land.
/// </summary>
public sealed class BindingAssetBindProbe : ScriptBehaviour
{
    public string Errors = "";
    public int Added;
    public int VolumeReadPercent;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            AudioSourceData source = AudioSourceData.Default;
            source.Clip = AssetRef<AudioClipAsset>.Find("assets://audio/tone.wav");
            source.Volume = 0.5f;
            source.Loop = true;
            source.PlayOnStart = false;
            Entity.AddComponent(in source);
            Added = HasComponent<AudioSourceData>() ? 1 : 0;
            VolumeReadPercent = (int)MathF.Round(Entity.AudioSource.Volume * 100.0f);
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Records the managed size of every ABI record of 15_bindings.md 2.4 (and of AssetRef&lt;T&gt;) plus the
/// NativeFunction enum's extent, so the native test compares them with the C++ static_asserts: the
/// BindingRecordSizesMatchDocumented and NativeFunctionEnumMatchesManifest cases of design 10. Offsets lists
/// every field of the records as "Record.Field=offset;" (those native table version 3 added included), so a swap
/// of two same-size fields shows too.
/// </summary>
public sealed class BindingRecordSizeProbe : ScriptBehaviour
{
    public int RayQuery;
    public int ShapeQuery;
    public int RaycastHit;
    public int AssetInfo;
    public int ModuleRecord;
    public int FrameStatsBlock;
    public int TransformData;
    public int UuidData;
    public int CollisionRecord;
    public int AssetRefPrefab;
    public int SpawnComponent;
    public int SpawnDesc;
    public int ManagedMemory;
    public int AntiAliasingSettings;
    public int FrameBlock;
    public int PublicRaycastHit;
    public int NativeFunctionCount;
    public int EntryCount;
    public int LastFunction;
    public string Offsets = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        RecordSizes();
        RecordOffsets();
    }

    private void RecordSizes()
    {
        RayQuery = Unsafe.SizeOf<RayQuery>();
        ShapeQuery = Unsafe.SizeOf<ShapeQuery>();
        RaycastHit = Unsafe.SizeOf<Interop.RaycastHit>();
        AssetInfo = Unsafe.SizeOf<AssetInfo>();
        ModuleRecord = Unsafe.SizeOf<ModuleRecord>();
        FrameStatsBlock = Unsafe.SizeOf<FrameStatsBlock>();
        TransformData = Unsafe.SizeOf<TransformData>();
        UuidData = Unsafe.SizeOf<UuidData>();
        CollisionRecord = Unsafe.SizeOf<CollisionRecord>();
        AssetRefPrefab = Unsafe.SizeOf<AssetRef<PrefabAsset>>();
        SpawnComponent = Unsafe.SizeOf<SpawnComponent>();
        SpawnDesc = Unsafe.SizeOf<SpawnDesc>();
        ManagedMemory = Unsafe.SizeOf<ManagedMemory>();
        AntiAliasingSettings = Unsafe.SizeOf<Conjure.AntiAliasingSettings>();
        FrameBlock = Unsafe.SizeOf<FrameBlock>();
        PublicRaycastHit = Unsafe.SizeOf<Conjure.RaycastHit>();
        NativeFunctionCount = Enum.GetValues(typeof(NativeFunction)).Length;
        EntryCount = NativeApi.EntryCount;
        LastFunction = (int)NativeFunction.PhysicsCharacterTryJump;
    }

    // Field names are string literals, not nameof: several are pointers or fixed buffers, which this project
    // (no unsafe blocks) cannot name. Marshal offsets equal the managed ones: these records hold no bool or char.
    // The public RaycastHit lists only the fields it shares with the native hit's tail: the layer and the
    // private trigger byte.
    private void RecordOffsets()
    {
        Add<RayQuery>("RayQuery", "Origin", "Direction", "MaxDistance", "LayerMask", "IgnoreEntity", "Flags", "Pad");
        Add<ShapeQuery>("ShapeQuery",
            "Ray", "Shape", "Pad0", "Pad1", "Pad2", "HalfExtents", "Radius", "Rotation", "PadTail");
        Add<Interop.RaycastHit>("RaycastHit", "Entity", "Point", "Normal", "Distance", "Layer", "IsTrigger");
        Add<Conjure.RaycastHit>("PublicRaycastHit", "Layer", "_isTrigger");
        Add<AssetInfo>("AssetInfo", "State", "Pad0", "Pad1", "Pad2", "Version", "TypeId");
        Add<ModuleRecord>("ModuleRecord",
            "VersionMajor", "VersionMinor", "VersionPatch", "State", "Kind", "Pad0", "Pad1", "FeatureFlags");
        Add<FrameStatsBlock>("FrameStatsBlock", "FrameMs", "PhaseMs", "SubmitMs", "FixedSteps", "JobsExecuted",
            "FrameMemoryHighWater", "ManagedAllocatedBytes", "ManagedHeapBytes", "ManagedCollections",
            "ManagedFullCollections");
        Add<TransformData>("TransformData", "Position", "Rotation", "Scale");
        Add<UuidData>("UuidData", "High", "Low");
        Add<CollisionRecord>("CollisionRecord", "Slot", "Other", "Point", "Normal", "Impulse", "Kind", "StepEnd");
        Add<CreateRequest>("CreateRequest", "Entity", "ClassHash", "Fields", "FieldsSize", "Flags", "OutSlot");
        Add<ScriptClassDesc>("ScriptClassDesc", "Hash", "FullName", "NameLength", "CallbackMask", "FieldCount");
        Add<ScriptFieldDesc>("ScriptFieldDesc", "Hash", "Name", "NameLength", "Kind", "ElementKind",
            "DefaultJson", "DefaultLength", "MetaJson", "MetaLength");
        Add<ManagedComponentDesc>("ManagedComponentDesc", "NameHash", "FullName", "NameLength", "Size",
            "Alignment", "LayoutHash", "SchemaJson", "SchemaLength");
        Add<QueryScope>("QueryScope", "ScopeId", "ChunkCount", "Chunks");
        Add<ChunkViewData>("ChunkViewData", "Entities", "Columns", "Count");
        Add<GamepadState>("GamepadState", "ButtonsDown", "ButtonsPressed", "ButtonsReleased", "Axes", "Connected");
        Add<InputBlock>("InputBlock", "KeysDown", "KeysPressed", "KeysReleased", "MouseX", "MouseY", "MouseDx",
            "MouseDy", "ScrollX", "ScrollY", "MouseButtonsDown", "MouseButtonsPressed", "MouseButtonsReleased",
            "Gamepads");
        Add<FrameBlock>("FrameBlock", "TimeSeconds", "UnscaledTimeSeconds", "DeltaTime", "FixedDeltaTime",
            "TimeScale", "FrameIndex", "FixedStepIndex", "CurrentPhase", "InPlayMode", "Input", "ScreenWidth",
            "ScreenHeight", "ContentScaleX", "ContentScaleY", "UiScale", "WindowState", "UiCapture",
            "UnscaledDeltaTime", "PendingTimeScale");
        Add<UiEventRecord>("UiEventRecord", "Instance", "Context", "Member", "Subscription", "SubscriptionGeneration",
            "PayloadOffset", "PayloadSize", "CallId", "Player", "Method", "Status", "Reserved");
        Add<SpawnComponent>("SpawnComponent", "TypeId", "Stride", "Data");
        Add<SpawnDesc>("SpawnDesc", "Components", "ComponentCount", "Count", "Parent", "Flags", "Pad");
        Add<ManagedMemory>("ManagedMemory",
            "ThreadAllocatedBytes", "HeapBytes", "Gen0Collections", "Gen2Collections");
        Add<Conjure.AntiAliasingSettings>("AntiAliasingSettings",
            "MsaaSampleCount", "Post", "Pad0", "Pad1", "Pad2", "FxaaSubpixel");
    }

    private void Add<T>(string record, params string[] fields)
    {
        foreach (string field in fields)
        {
            Offsets += record + "." + field + "=" + Marshal.OffsetOf<T>(field).ToInt32() + ";";
        }
    }
}

/// <summary>
/// Reads the module registry: the count, the state of conjure.ecs, an unknown name and the first record.
/// </summary>
public sealed class BindingModulesProbe : ScriptBehaviour
{
    public string Errors = "";
    public int Count;
    public int EcsLoaded;
    public int UnknownLoaded;
    public string FirstName = "";
    public int EcsIsEngine;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Count = Modules.Registry.Count;
            EcsLoaded = Modules.Registry.IsLoaded("conjure.ecs") ? 1 : 0;
            UnknownLoaded = Modules.Registry.IsLoaded("conjure.no_such_module") ? 1 : 0;
            FirstName = Count > 0 ? Modules.Registry.Get(0).Name : "";
            ModuleInfo? ecs = Modules.Registry.Find("conjure.ecs");
            EcsIsEngine = ecs.HasValue && ecs.Value.Kind == ModuleKind.Engine ? 1 : 0;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Injects a key press, sees it in the next frame's snapshot, releases it, reads the empty clipboard of the null
/// window (EmptyClipboard, "" rather than an exception) and then round-trips the clipboard.
/// </summary>
public sealed class BindingInputProbe : ScriptBehaviour
{
    public string Errors = "";
    public int PressedSameFrame;
    public int PressedNextFrame;
    public int DownNextFrame;
    public int ReleasedLater;
    public string EmptyClipboard = "unset";
    public string Clipboard = "";
    public int GamepadNameEmpty;
    public int Updates;

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        try
        {
            if (Updates == 1)
            {
                Input.Inject.Key(Key.Space, ButtonAction.Press);
                PressedSameFrame = Input.IsKeyPressed(Key.Space) ? 1 : 0;
                EmptyClipboard = Input.Clipboard;
                Input.Clipboard = "managed clipboard";
                Clipboard = Input.Clipboard;
                GamepadNameEmpty = Input.GamepadName(0).Length == 0 ? 1 : 0;
                return;
            }
            if (Updates == 2)
            {
                PressedNextFrame = Input.IsKeyPressed(Key.Space) ? 1 : 0;
                DownNextFrame = Input.IsKeyDown(Key.Space) ? 1 : 0;
                Input.Inject.Key(Key.Space, ButtonAction.Release);
                return;
            }
            if (Updates == 3)
            {
                ReleasedLater = Input.IsKeyReleased(Key.Space) ? 1 : 0;
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Presses a key, a mouse button and a gamepad button, keeps them down for a frame and releases them, and
/// records Pressed, Down, Held and Released of each as four digits per frame ("1100 0110 0001" is the
/// expected story). Aliased counts the queries with an out-of-range button or gamepad index that answered true
/// while the real buttons were down; LastValid counts the Down and Held queries of the last mouse and gamepad
/// buttons (Button8, DpadLeft) that answered true on the frame after their press, 4 when the range check keeps them.
/// </summary>
public sealed class BindingInputHeldProbe : ScriptBehaviour
{
    private const int Pad = 1;
    private const MouseButton AliasOfRight = (MouseButton)33;
    private const GamepadButton AliasOfY = (GamepadButton)35;

    public string Errors = "";
    public string KeyFrames = "";
    public string MouseFrames = "";
    public string GamepadFrames = "";
    public int Aliased = -1;
    public int LastValid = -1;
    public int Updates;

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        try
        {
            if (Updates == 1)
            {
                Input.Inject.Key(Key.Space, ButtonAction.Press);
                Input.Inject.MouseButton(MouseButton.Right, ButtonAction.Press);
                Input.Inject.GamepadButton(Pad, GamepadButton.Y, ButtonAction.Press);
                Input.Inject.MouseButton(MouseButton.Button8, ButtonAction.Press);
                Input.Inject.GamepadButton(Pad, GamepadButton.DpadLeft, ButtonAction.Press);
                return;
            }
            if (Updates > 4)
            {
                return;
            }
            Record();
            if (Updates == 3)
            {
                Aliased = CountTrue(
                    Input.IsMouseButtonDown(AliasOfRight),
                    Input.IsMouseButtonHeld(AliasOfRight),
                    Input.IsGamepadButtonDown(Pad, AliasOfY),
                    Input.IsGamepadButtonHeld(Pad, AliasOfY),
                    Input.IsGamepadButtonHeld(Input.GamepadCount, GamepadButton.Y),
                    Input.IsGamepadButtonHeld(-1, GamepadButton.Y),
                    Input.IsKeyHeld((Key)(512 + (int)Key.Space)));
                LastValid = CountTrue(
                    Input.IsMouseButtonDown(MouseButton.Button8),
                    Input.IsMouseButtonHeld(MouseButton.Button8),
                    Input.IsGamepadButtonDown(Pad, GamepadButton.DpadLeft),
                    Input.IsGamepadButtonHeld(Pad, GamepadButton.DpadLeft));
                Input.Inject.Key(Key.Space, ButtonAction.Release);
                Input.Inject.MouseButton(MouseButton.Right, ButtonAction.Release);
                Input.Inject.GamepadButton(Pad, GamepadButton.Y, ButtonAction.Release);
                Input.Inject.MouseButton(MouseButton.Button8, ButtonAction.Release);
                Input.Inject.GamepadButton(Pad, GamepadButton.DpadLeft, ButtonAction.Release);
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void Record()
    {
        string separator = KeyFrames.Length == 0 ? "" : " ";
        KeyFrames += separator + Digits(
            Input.IsKeyPressed(Key.Space), Input.IsKeyDown(Key.Space),
            Input.IsKeyHeld(Key.Space), Input.IsKeyReleased(Key.Space));
        MouseFrames += separator + Digits(
            Input.IsMouseButtonPressed(MouseButton.Right), Input.IsMouseButtonDown(MouseButton.Right),
            Input.IsMouseButtonHeld(MouseButton.Right), Input.IsMouseButtonReleased(MouseButton.Right));
        GamepadFrames += separator + Digits(
            Input.IsGamepadButtonPressed(Pad, GamepadButton.Y), Input.IsGamepadButtonDown(Pad, GamepadButton.Y),
            Input.IsGamepadButtonHeld(Pad, GamepadButton.Y), Input.IsGamepadButtonReleased(Pad, GamepadButton.Y));
    }

    private static int CountTrue(params bool[] answers)
    {
        int count = 0;
        foreach (bool answer in answers)
        {
            count += answer ? 1 : 0;
        }
        return count;
    }

    private static string Digits(bool pressed, bool down, bool held, bool released) =>
        (pressed ? "1" : "0") + (down ? "1" : "0") + (held ? "1" : "0") + (released ? "1" : "0");
}

/// <summary>
/// Casts the same ray down onto the test's static box without a mask and with LayerMask.None.
/// </summary>
public sealed class BindingLayerMaskProbe : ScriptBehaviour
{
    public string Errors = "";
    public int HitDefault = -1;
    public int HitNone = -1;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Vector3 origin = new Vector3(0.0f, 5.0f, 0.0f);
            HitDefault = Physics.Raycast(origin, -Vector3.UnitY, 10.0f, out _) ? 1 : 0;
            HitNone = Physics.Raycast(origin, -Vector3.UnitY, 10.0f, out _, LayerMask.None) ? 1 : 0;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Sets Volume, Pitch and Loop of its entity's audio source once and counts the asset_ref_bind calls they
/// cost.
/// </summary>
public sealed class BindingAudioFieldsProbe : ScriptBehaviour
{
    public string Errors = "";
    public int BindCalls = -1;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            // The writes happen in every build; only the bind count needs the counters, which Distribution lacks.
            int? before = ProbeSupport.CallCountOrNull(NativeFunction.AssetRefBind);
            AudioSource source = Entity.AudioSource;
            source.Volume = 0.25f;
            source.Pitch = 1.5f;
            source.Loop = true;
            int? after = ProbeSupport.CallCountOrNull(NativeFunction.AssetRefBind);
            BindCalls = before.HasValue && after.HasValue ? after.Value - before.Value : -1;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Compares colors with the == and != operators (compiling this is half the test).
/// </summary>
public sealed class BindingColorProbe : ScriptBehaviour
{
    public int EqualWhite = -1;
    public int DifferentBlack = -1;

    protected override void OnUpdate(float deltaTime)
    {
        EqualWhite = Color.White == new Color(1.0f, 1.0f, 1.0f) ? 1 : 0;
        DifferentBlack = Color.White != Color.Black ? 1 : 0;
    }
}

/// <summary>
/// Records the EnginePhase names in declaration order and whether there is one per FrameStats phase.
/// </summary>
public sealed class BindingEnginePhaseProbe : ScriptBehaviour
{
    public string Names = "";
    public int MatchesPhaseCount = -1;

    protected override void OnUpdate(float deltaTime)
    {
        Names = string.Join(",", Enum.GetNames(typeof(EnginePhase))).ToUpperInvariant();
        MatchesPhaseCount = Enum.GetValues(typeof(EnginePhase)).Length == FrameStats.PhaseCount ? 1 : 0;
    }
}

/// <summary>
/// A script changes a scalar or mutates the container it created before OnUpdate. No Load calls.
/// </summary>
public sealed class ScriptAssetChangeProbe : ScriptBehaviour
{
    public AssetRef<AudioClipAsset> Single;
    public AssetRef<AudioClipAsset>[] Array = new AssetRef<AudioClipAsset>[1];
    public List<AssetRef<AudioClipAsset>> Many = new() { default };
    public int Mode;
    public int Frames;
    public int ReadyAtAssignment = -1;

    protected override void OnUpdate(float deltaTime)
    {
        ++Frames;
        if (Frames != 2 && Frames != 6)
        {
            return;
        }
        AssetRef<AudioClipAsset> clip = default;
        if (Frames == 2)
        {
            clip = AssetRef<AudioClipAsset>.Find("assets://audio/tone.wav");
            ReadyAtAssignment = clip.IsLoaded ? 1 : 0;
        }
        switch (Mode)
        {
            case 0:
                Single = clip;
                break;
            case 1:
                Array[0] = clip;
                break;
            case 2:
                Many[0] = clip;
                break;
            case 3:
                if (Frames == 2)
                {
                    AudioSourceData data = AudioSourceData.Default;
                    data.PlayOnStart = false;
                    data.Loop = true;
                    Entity.AddComponent(in data);
                    AudioSource speaker = Entity.AudioSource;
                    speaker.Clip = clip;
                    speaker.Play();
                }
                break;
        }
    }
}

/// <summary>
/// Reads back a bound audio source, swaps only the clip id for a prefab's (keeping the stale slot pointer) and
/// writes it again: the mismatched reference must land unbound.
/// </summary>
public sealed class BindingAssetMismatchProbe : ScriptBehaviour
{
    public string Errors = "";
    public int BoundBefore = -1;
    public int StillBound = -1;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            AudioSourceData source = AudioSourceData.Default;
            source.Clip = AssetRef<AudioClipAsset>.Find("assets://audio/tone.wav");
            source.PlayOnStart = false;
            Entity.AddComponent(in source);
            AudioSourceData readBack = GetComponent<AudioSourceData>();
            BoundBefore = readBack.Clip.IsBound ? 1 : 0;
            AssetId prefab = AssetRef<PrefabAsset>.Find("assets://prefabs/other.prefab").Id;
            Unsafe.As<AssetRef<AudioClipAsset>, AssetId>(ref readBack.Clip) = prefab;
            SetComponent(in readBack);
            StillBound = GetComponent<AudioSourceData>().Clip.IsBound ? 1 : 0;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// A script with no callbacks: EntityFailureProbe fills an entity's script set with it.
/// </summary>
public class BindingIdleScript : ScriptBehaviour
{
}

public sealed class BindingIdleSecond : BindingIdleScript
{
}

public sealed class BindingIdleThird : BindingIdleScript
{
}

public sealed class BindingIdleFourth : BindingIdleScript
{
}

public sealed class BindingIdleFifth : BindingIdleScript
{
}

public sealed class BindingIdleSixth : BindingIdleScript
{
}

public sealed class BindingIdleSeventh : BindingIdleScript
{
}

public sealed class BindingIdleEighth : BindingIdleScript
{
}

public sealed class BindingIdleNinth : BindingIdleScript
{
}


public sealed class DuplicateScriptProbe : ScriptBehaviour
{
    public string Queued = "";
    public string Message = "";
    public string Derived = "";

    protected override void OnUpdate(float deltaTime)
    {
        if (Queued.Length != 0)
        {
            return;
        }
        Entity target = Conjure.Entity.Create("Cart");
        target.AddScript<BindingIdleScript>();
        try
        {
            target.AddScript<BindingIdleScript>();
        }
        catch (InvalidOperationException exception)
        {
            Message = exception.Message;
        }
        Derived = ProbeSupport.Catch(() => target.AddScript<BindingIdleSecond>());
        Entity other = Conjure.Entity.Create("Another");
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            other.AddScript<BindingIdleScript>();
            Queued = ProbeSupport.Catch(() => other.AddScript<BindingIdleScript>());
        }
    }
}

/// <summary>
/// A user-defined mirror of the same component as LocalTransform.
/// </summary>
[NativeComponent("conjure.scene.local_transform")]
[StructLayout(LayoutKind.Sequential)]
public struct PoseMirror
{
    public Vector3 Position;
    public Quaternion Rotation;
    public Vector3 Scale;
}

/// <summary>
/// Captures exceptions at the script boundary, including a reserved id and two consecutive set failures.
/// </summary>
public sealed class PoseFailureProbe : ScriptBehaviour
{
    public string Write = "";
    public string Missing = "";
    public string Reserved = "";
    public string Mirror = "";
    public string Local = "";

    protected override void OnUpdate(float deltaTime)
    {
        if (Write.Length != 0)
        {
            return;
        }
        Transform transform = Entity.Transform;
        Local = Capture(() => transform.Local = default);
        Entity bare = Conjure.Entity.Create();
        Write = Capture(() => Entity.SetComponent(default(LocalTransform)));
        Missing = Capture(() => bare.SetComponent(LocalTransform.Identity));
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            Entity reserved = Conjure.Entity.Create();
            Reserved = Capture(() => reserved.AddComponent(default(LocalTransform)));
            Mirror = Capture(() => reserved.AddComponent(default(PoseMirror)));
        }
    }

    private static string Capture(Action action)
    {
        try
        {
            action();
            return "no exception";
        }
        catch (Exception exception)
        {
            return exception.GetType().Name + " " + exception.Message;
        }
    }
}

/// <summary>
/// Drives every failure of the Entity component and script calls (code sweep F631): a dead entity throws
/// EntityNotAliveException, a present or missing component InvalidOperationException, RemoveComponent and
/// Destroy answer false, and a query scope defers an add instead of failing it (the flush then applies it like
/// a set), and a first AddScript, which needs a structural change, is deferred to the scope's end (code sweep F069).
/// </summary>
public sealed class EntityFailureProbe : ScriptBehaviour
{
    public string Errors = "";
    public string AddDead = "";
    public string SetDead = "";
    public string GetDead = "";
    public string AddScriptDead = "";
    public string DataGetDead = "";
    public string DataSetDead = "";
    public string DeadMessage = "";
    public int RemoveDead = -1;
    public int DestroyDead = -1;
    public string AddFirst = "";
    public string AddPresent = "";
    public string PresentMessage = "";
    public string SetPresent = "";
    public string SetMissing = "";
    public string GetMissing = "";
    public string MissingMessage = "";
    public string WrapperAddPresent = "";
    public string WrapperSetMissing = "";
    public string DataSetMissing = "";
    public int RemovePresent = -1;
    public int RemoveMissing = -1;
    public int DestroyAlive = -1;
    public string ScriptsUpToMax = "";
    public string ScriptPastMax = "";
    public string ScopeAddPresent = "";
    public string ScopeAddReserved = "";
    public string ScopeAddScriptFresh = "";
    public string ScopeAddScriptHolder = "";
    public int ScopeLayerAfter = -1;
    public int ScopeReservedAlive = -1;
    public int ScopeReservedLayer = -1;
    public string ScopeReservedScripts = "";
    public string ScopeReservedPastMax = "";
    public long ScopeReservedId;
    public string ScopeReservedSetters = "";
    public string ScopeSpawnedTagInside = "unset";
    public int ScopeSpawnedLayerInside;
    public string ScopeSpawnedName = "";
    public string ScopeSpawnedTag = "";
    public int ScopeSpawnedLayer = -1;
    public int ScopeSpawnedEnabled = -1;
    public int Ran;

    private static void FillScripts(Entity target)
    {
        target.AddScript<BindingIdleScript>();
        target.AddScript<BindingIdleSecond>();
        target.AddScript<BindingIdleThird>();
        target.AddScript<BindingIdleFourth>();
        target.AddScript<BindingIdleFifth>();
        target.AddScript<BindingIdleSixth>();
        target.AddScript<BindingIdleSeventh>();
        target.AddScript<BindingIdleEighth>();
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            ProbeDead();
            ProbeAlive();
            ProbeScope();
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void ProbeDead()
    {
        Entity dead = ProbeSupport.Dead;
        AddDead = ProbeSupport.Catch(() => dead.AddComponent(new Layer { Index = 1 }));
        SetDead = ProbeSupport.Catch(() => dead.SetComponent(new Layer { Index = 1 }));
        GetDead = ProbeSupport.Catch(() => { _ = dead.GetComponent<Layer>(); });
        AddScriptDead = ProbeSupport.Catch(() => dead.AddScript<BindingIdleScript>());
        DataGetDead = ProbeSupport.Catch(() => { _ = dead.AudioSource.Data; });
        DataSetDead = ProbeSupport.Catch(() =>
        {
            AudioSource source = dead.AudioSource;
            source.Data = AudioSourceData.Default;
        });
        try
        {
            dead.SetComponent(new Layer { Index = 1 });
        }
        catch (EntityNotAliveException exception)
        {
            DeadMessage = exception.Message;
        }
        RemoveDead = dead.RemoveComponent<Layer>() ? 1 : 0;
        DestroyDead = dead.Destroy() ? 1 : 0;
    }

    private void ProbeAlive()
    {
        Entity target = Conjure.Entity.Create("failure_target");
        AddFirst = ProbeSupport.Catch(() => target.AddComponent(new Layer { Index = 2 }));
        AddPresent = ProbeSupport.Catch(() => target.AddComponent(new Layer { Index = 3 }));
        try
        {
            target.AddComponent(new Layer { Index = 3 });
        }
        catch (InvalidOperationException exception)
        {
            PresentMessage = exception.Message;
        }
        SetPresent = ProbeSupport.Catch(() => target.SetComponent(new Layer { Index = 4 }));
        SetMissing = ProbeSupport.Catch(() => target.SetComponent(new AudioListenerData { Gain = 1.0f }));
        GetMissing = ProbeSupport.Catch(() => { _ = target.GetComponent<AudioListenerData>(); });
        try
        {
            target.SetComponent(new AudioListenerData { Gain = 1.0f });
        }
        catch (InvalidOperationException exception)
        {
            MissingMessage = exception.Message;
        }
        WrapperAddPresent = ProbeSupport.Catch(() => AddComponent(GetComponent<LocalTransform>()));
        WrapperSetMissing = ProbeSupport.Catch(() => SetComponent(new AudioListenerData { Gain = 1.0f }));
        DataSetMissing = ProbeSupport.Catch(() =>
        {
            AudioSource source = target.AudioSource;
            source.Data = AudioSourceData.Default;
        });
        RemovePresent = target.RemoveComponent<Layer>() ? 1 : 0;
        RemoveMissing = target.RemoveComponent<Layer>() ? 1 : 0;

        Entity scripted = Conjure.Entity.Create("failure_scripted");
        ScriptsUpToMax = ProbeSupport.Catch(() => FillScripts(scripted));
        ScriptPastMax = ProbeSupport.Catch(() => scripted.AddScript<BindingIdleNinth>());

        Entity doomed = Conjure.Entity.Create("failure_doomed");
        DestroyAlive = doomed.Destroy() ? 1 : 0;
    }

    private void ProbeScope()
    {
        Entity target = Conjure.Entity.Create("scope_target");
        target.AddComponent(new Layer { Index = 5 });
        Entity fresh = Conjure.Entity.Create("scope_fresh");
        Entity holder = Conjure.Entity.Create("scope_holder");
        holder.AddScript<BindingIdleScript>();
        Entity reserved = Conjure.Entity.Null;
        Entity spawned = Conjure.Entity.Null;
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            // Deferred to the scope end: the call cannot see that the entity already has a Layer.
            ScopeAddPresent = ProbeSupport.Catch(() => target.AddComponent(new Layer { Index = 6 }));
            // A reserved entity is not alive until the scope closes; the add is recorded behind its create and the
            // entity is created with the component (code sweep OWN-P2).
            reserved = Conjure.Entity.Create("scope_reserved");
            Entity reservedCopy = reserved;
            ScopeAddReserved = ProbeSupport.Catch(() => reservedCopy.AddComponent(new Layer { Index = 7 }));
            ScopeReservedScripts = ProbeSupport.Catch(() => FillScripts(reservedCopy));
            // The status picks the exception, not IsAlive (false for a reserved entity): the entity refused.
            ScopeReservedPastMax = ProbeSupport.Catch(() => reservedCopy.AddScript<BindingIdleNinth>());
            // The Entity setters record on a reserved entity too, while its getters answer as for a dead one.
            spawned = Conjure.Entity.Create();
            Entity spawnedCopy = spawned;
            ScopeReservedSetters = ProbeSupport.Catch(() =>
            {
                spawnedCopy.Name = "scope_spawned";
                spawnedCopy.Tag = "scope_tag";
                spawnedCopy.Layer = 9;
                spawnedCopy.Enabled = false;
            });
            ScopeSpawnedTagInside = spawned.Tag;
            ScopeSpawnedLayerInside = spawned.Layer;
            // A first script needs the script component, a structural change the scope defers: the component is
            // added when the scope closes (code sweep F069). A further script only joins the set the entity has.
            ScopeAddScriptFresh = ProbeSupport.Catch(() => fresh.AddScript<BindingIdleScript>());
            ScopeAddScriptHolder = ProbeSupport.Catch(() => holder.AddScript<BindingIdleSecond>());
        }
        ScopeLayerAfter = target.GetComponent<Layer>().Index;
        ScopeReservedAlive = reserved.IsAlive ? 1 : 0;
        ScopeReservedLayer = reserved.TryGetComponent(out Layer reservedLayer) ? reservedLayer.Index : -1;
        ScopeReservedId = (long)reserved.Id;
        ScopeSpawnedName = spawned.Name;
        ScopeSpawnedTag = spawned.Tag;
        ScopeSpawnedLayer = spawned.Layer;
        ScopeSpawnedEnabled = spawned.Enabled ? 1 : 0;
    }
}

/// <summary>
/// The Name property's setter and the obsolete SetName forward (code sweep F631).
/// </summary>
public sealed class EntityNameProbe : ScriptBehaviour
{
    public string Errors = "";
    public string AfterSet = "";
    public int FoundByNewName = -1;
    public string AfterForward = "";
    public int ClearedByEmpty = -1;
    public int ClearedByNull = -1;
    public string DeadSetter = "";
    public string DeadGetter = "unset";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Entity target = Conjure.Entity.Create("before");
            target.Name = "renamed";
            AfterSet = target.Name;
            FoundByNewName = Conjure.Entity.Find("renamed") == target ? 1 : 0;
#pragma warning disable CS0618 // SetName is the obsolete forward under test.
            target.SetName("forwarded");
#pragma warning restore CS0618
            AfterForward = target.Name;
            target.Name = "";
            ClearedByEmpty = target.Name.Length == 0 ? 1 : 0;
            target.Name = "again";
            target.Name = null;
            ClearedByNull = target.Name.Length == 0 ? 1 : 0;
            Entity dead = ProbeSupport.Dead;
            DeadSetter = ProbeSupport.Catch(() => dead.Name = "ghost");
            DeadGetter = dead.Name;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Different scripts write the same target through a shared helper. Each script type should get a single warning.
/// </summary>
public sealed class ParentWriterProbe : ScriptBehaviour
{
    public int Writes;
    public string Errors = "";

    internal static int Write(ref string errors)
    {
        try
        {
            Parent link = new Parent { Value = Conjure.Entity.Find("next") };
            Conjure.Entity.Find("child").SetComponent(link);
            return 1;
        }
        catch (Exception exception)
        {
            errors += exception.Message + "\n";
            return 0;
        }
    }

    protected override void OnUpdate(float deltaTime)
    {
        Writes += Write(ref Errors);
    }
}

public sealed class OtherParentWriterProbe : ScriptBehaviour
{
    public int Writes;
    public string Errors = "";

    protected override void OnUpdate(float deltaTime)
    {
        Writes += ParentWriterProbe.Write(ref Errors);
    }
}

/// <summary>
/// The Tag property both ways, TagId and the obsolete SetTag forward (code sweep OWN-TAG).
/// </summary>
public sealed class EntityTagProbe : ScriptBehaviour
{
    /// <summary>
    /// A text no native code interns: written as a StringId it has a hash and no spelling.
    /// </summary>
    private const string UnspelledText = "probe.own_tag.never_interned";

    public string Errors = "";
    public string Untagged = "unset";
    public int UntaggedIdNull = -1;
    public string AfterSet = "";
    public int IdMatchesText = -1;
    public int HasTagAfterSet = -1;
    public int FoundByTag = -1;
    public int LongRoundTrip = -1;
    public string AfterForward = "";
    public int ClearedByEmpty = -1;
    public int ClearedByNull = -1;
    public string Unspelled = "unset";
    public int UnspelledIdKept = -1;
    public string DeadSetter = "";
    public string DeadForward = "";
    public string DeadGetter = "unset";
    public int DeadIdNull = -1;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Entity target = Conjure.Entity.Create("tagged");
            Untagged = target.Tag;
            UntaggedIdNull = target.TagId.IsNull ? 1 : 0;

            target.Tag = "Enemy";
            AfterSet = target.Tag;
            IdMatchesText = target.TagId == StringId.Of("Enemy") ? 1 : 0;
            HasTagAfterSet = target.HasTag("Enemy") ? 1 : 0;
            Span<Entity> found = stackalloc Entity[2];
            FoundByTag = Conjure.Entity.FindByTag("Enemy", found) == 1 && found[0] == target ? 1 : 0;

            // Longer than Utf8Marshal.ScratchSize in UTF-8 bytes: the getter's second call into a heap buffer.
            string longTag = new string('\u00e9', Utf8Marshal.ScratchSize) + "!";
            target.Tag = longTag;
            LongRoundTrip = target.Tag == longTag ? 1 : 0;

#pragma warning disable CS0618 // SetTag is the obsolete forward under test.
            target.SetTag("forwarded");
#pragma warning restore CS0618
            AfterForward = target.Tag;

            target.Tag = "";
            ClearedByEmpty = target.Tag.Length == 0 && target.TagId.IsNull ? 1 : 0;
            target.Tag = "again";
            target.Tag = null;
            ClearedByNull = target.Tag.Length == 0 && target.TagId.IsNull ? 1 : 0;

            Tag unspelled = new Tag { Value = StringId.Of(UnspelledText) };
            if (target.HasComponent<Tag>())
            {
                target.SetComponent(unspelled);
            }
            else
            {
                target.AddComponent(unspelled);
            }
            Unspelled = target.Tag;
            UnspelledIdKept = target.TagId == StringId.Of(UnspelledText) ? 1 : 0;

            Entity dead = ProbeSupport.Dead;
            DeadSetter = ProbeSupport.Catch(() => dead.Tag = "ghost");
#pragma warning disable CS0618 // SetTag is the obsolete forward under test.
            DeadForward = ProbeSupport.Catch(() => dead.SetTag("ghost"));
#pragma warning restore CS0618
            DeadGetter = dead.Tag;
            DeadIdNull = dead.TagId.IsNull ? 1 : 0;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Forward / Right / Up stay in parent space while WorldForward / WorldRight / WorldUp follow the parent chain
/// (code sweep F631). The probe's entity is the parent, turned 90 degrees about +Y and scaled by 2; its child
/// starts at identity. Axes are recorded as "x,y,z" in thousandths.
/// </summary>
public sealed class WorldAxisProbe : ScriptBehaviour
{
    public string Errors = "";
    public string Forward = "";
    public string WorldForward = "";
    public string WorldRight = "";
    public string WorldUp = "";
    public string MirroredForward = "";
    public string CollapsedForward = "";
    public string CollapsedRight = "";
    public string TinyForward = "";
    public string FaintForward = "";
    public string LookAtWorldForward = "";
    public string LookAtForward = "";
    public string DeadAxis = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Transform parent = Transform;
            parent.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI * 0.5f);
            parent.Scale = new Vector3(2.0f, 2.0f, 2.0f);
            Span<Entity> children = stackalloc Entity[1];
            Conjure.Entity.CreateMany(1, children, Entity);
            Transform child = children[0].Transform;

            Forward = ProbeSupport.Axis(child.Forward);
            WorldForward = ProbeSupport.Axis(child.WorldForward);
            WorldRight = ProbeSupport.Axis(child.WorldRight);
            WorldUp = ProbeSupport.Axis(child.WorldUp);

            child.Scale = new Vector3(1.0f, 1.0f, -1.0f);
            MirroredForward = ProbeSupport.Axis(child.WorldForward);
            child.Scale = new Vector3(1.0f, 1.0f, 0.0f);
            CollapsedForward = ProbeSupport.Axis(child.WorldForward);
            CollapsedRight = ProbeSupport.Axis(child.WorldRight);
            child.Scale = new Vector3(1.0f, 1.0f, 1e-7f);
            TinyForward = ProbeSupport.Axis(child.WorldForward);
            child.Scale = new Vector3(1.0f, 1.0f, 1e-23f);   // its squared length underflows to zero
            FaintForward = ProbeSupport.Axis(child.WorldForward);
            child.Scale = Vector3.One;

            Vector3 origin = child.World.Position;
            child.LookAt(origin + new Vector3(3.0f, 0.0f, 4.0f));
            LookAtWorldForward = ProbeSupport.Axis(child.WorldForward);
            LookAtForward = ProbeSupport.Axis(child.Forward);

            Entity dead = ProbeSupport.Dead;
            DeadAxis = ProbeSupport.Catch(() => { _ = dead.Transform.WorldForward; });
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// The component facades on entities a ComponentQuery scope reserved (owner ruling 2026-11-24, code sweep OWN-P2):
/// the writes never throw, are kept in call order and made once the scope closed; the reads throw as for a dead
/// entity; a Destroy recorded in the scope drops the kept writes. The second update leaks a scope, which native
/// force-closes: the next managed call makes its kept write.
/// </summary>
public sealed class ReservedFacadeProbe : ScriptBehaviour
{
    public string Errors = "";
    public string InsideWrites = "";
    public string InsidePositionRead = "";
    public string InsideVolumeRead = "";
    public int InsidePlaying = -1;
    public string DoomedWrites = "";
    public long SpawnedId;
    public long DoomedId;
    public long LeakedId;
    public float PositionX;
    public float PositionY;
    public float ScaleX;
    public float Volume;
    public int Updates;

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        try
        {
            if (Updates == 1)
            {
                RunClosedScope();
            }
            else if (Updates == 2)
            {
                RunLeakedScope();
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void RunClosedScope()
    {
        Entity spawned = Conjure.Entity.Null;
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            // CreateMany gives the entity a local transform (Entity.Create makes a bare one).
            Span<Entity> created = stackalloc Entity[1];
            Conjure.Entity.CreateMany(1, created);
            spawned = created[0];
            Entity copy = spawned;
            AudioSourceData source = AudioSourceData.Default;
            source.Clip = AssetRef<AudioClipAsset>.Find("assets://audio/tone.wav");
            source.PlayOnStart = false;
            InsideWrites = ProbeSupport.Catch(() =>
            {
                // In call order after the flush: the pose the flush gave the entity, then each write on top of it.
                Transform transform = copy.Transform;
                transform.Position = new Vector3(1.0f, 2.0f, 3.0f);
                transform.Translate(new Vector3(10.0f, 0.0f, 0.0f));
                transform.Scale = new Vector3(2.0f, 2.0f, 2.0f);
                // The component request lands at the flush, before the facade writes that need it.
                copy.AddComponent(in source);
                AudioSource speaker = copy.AudioSource;
                speaker.Volume = 0.5f;
                speaker.Play();
            });
            InsidePositionRead = ProbeSupport.Catch(() => _ = copy.Transform.Position);
            InsideVolumeRead = ProbeSupport.Catch(() => _ = copy.AudioSource.Volume);
            InsidePlaying = copy.AudioSource.IsPlaying ? 1 : 0;

            Entity doomed = Conjure.Entity.Create("facade_doomed");
            DoomedId = (long)doomed.Id;
            DoomedWrites = ProbeSupport.Catch(() =>
            {
                Transform transform = doomed.Transform;
                transform.Position = new Vector3(5.0f, 5.0f, 5.0f);
                doomed.AudioSource.Play();
                doomed.Destroy();
            });
        }
        SpawnedId = (long)spawned.Id;
        Vector3 position = spawned.Transform.Position;
        PositionX = position.X;
        PositionY = position.Y;
        ScaleX = spawned.Transform.Scale.X;
        Volume = spawned.AudioSource.Volume;
    }

    private void RunLeakedScope()
    {
        // Left open on purpose: native force-closes it with a WARN when this call returns, and flushes it.
        ComponentQuery leaked = ComponentQuery.Begin<LocalTransform>();
        Span<Entity> created = stackalloc Entity[1];
        Conjure.Entity.CreateMany(1, created);
        Entity spawned = created[0];
        Transform transform = spawned.Transform;
        transform.Position = new Vector3(7.0f, 0.0f, 0.0f);
        LeakedId = (long)spawned.Id;
        _ = leaked.ChunkCount;
    }
}

/// <summary>
/// Instantiates a prefab inside a ComponentQuery scope and destroys the root in the same scope (owner ruling
/// 2026-11-24, code sweep OWN-P2): Destroy returns true and no part of the instance is ever created.
/// </summary>
public sealed class ReservedPrefabDestroyProbe : ScriptBehaviour
{
    public string Errors = "";
    public string Path = "assets://prefabs/lamp.prefab";
    public int DestroyResult = -1;
    public int AliveInside = -1;
    public int AliveAfter = -1;
    public long RootId;
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Entity root = Conjure.Entity.Null;
            using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
            {
                root = Prefab.Find(Path).Instantiate();
                AliveInside = root.IsAlive ? 1 : 0;
                Transform transform = root.Transform;
                transform.Position = new Vector3(3.0f, 0.0f, 0.0f);
                DestroyResult = root.Destroy() ? 1 : 0;
            }
            RootId = (long)root.Id;
            AliveAfter = root.IsAlive ? 1 : 0;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}

/// <summary>
/// Instantiates a prefab in each lifecycle callback a change of the play state or a hot reload runs. A prefab that is
/// not loaded throws, which the host logs.
/// </summary>
public sealed class PrefabLifecycleProbe : ScriptBehaviour
{
    public string Path = "assets://prefabs/lamp.prefab";

    protected override void OnCreate()
    {
        _ = Prefab.Find(Path).Instantiate();
    }

    protected override void OnReload()
    {
        _ = Prefab.Find(Path).Instantiate();
    }

    protected override void OnDestroy()
    {
        _ = Prefab.Find(Path).Instantiate();
    }
}

public sealed class ImmediateSpritePlayProbe : ScriptBehaviour
{
    public int Before = -1;
    public int ImmediatelyAfter = -1;
    public string Error = "";

    protected override void OnCreate()
    {
        Before = Entity.SpriteAnimation.IsPlaying ? 1 : 0;
        Error = ProbeSupport.Catch(() => Entity.SpriteAnimation.Play("Run"));
        ImmediatelyAfter = Entity.SpriteAnimation.IsPlaying ? 1 : 0;
    }
}

public sealed class PendingSpriteNameProbe : ScriptBehaviour
{
    public string Error = "";

    protected override void OnCreate()
    {
        Error = ProbeSupport.Catch(() => Entity.SpriteAnimation.Play("Jmup_455_É"));
    }
}

public sealed class SpriteFrameProbe : ScriptBehaviour
{
    private SpriteFrame _pose;
    private SpriteFrame _callbacks;
    private SpriteFrame _occasional;
    private SpriteFrame _waiting;
    private int _fixedInFrame;
    private ulong _callbackHits;
    public int Index;
    public double Position;
    public string Name = "";
    public int First;
    public int Steps;
    public int Hits;
    public int Fresh;
    public int Sparse;
    public int SinceWaiting;
    public int Unexpected;
    public int FixedReads;
    public int LateReads;
    public long Bytes = -1;

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        Entity.SpriteAnimation.ReadFrame(ref _callbacks);
        _callbackHits += _callbacks.Entries("Run", 3);
        ++_fixedInFrame;
        ++FixedReads;
    }

    protected override void OnUpdate(float deltaTime)
    {
        SpriteAnimation animation = Entity.SpriteAnimation;
        animation.ReadFrame(ref _pose);
        Index = _pose.Index;
        Position = _pose.Position;
        Name = _pose.Name.ToString();
        First = (int)_pose.Entries("Run", 1);
        Steps = (int)(_pose.Entries("Run", 2) + _pose.Entries("Run", 4));
        Hits = (int)_pose.Entries("Run", 3);
        if (_fixedInFrame > 0 && (_callbacks.Index != Index || _callbacks.Position != Position))
        {
            ++Unexpected;
        }
        if (_pose.Entries("Run", 3) != (ulong)Hits || _pose.Entries("run", 3) != 0 ||
            _pose.Entries("Run", 0) != 0 || _pose.Entries("Run", 5) != 0)
        {
            ++Unexpected;
        }
        animation.ReadFrame(ref _callbacks);
        _callbackHits += _callbacks.Entries("Run", 3);
        SpriteFrame fresh = default;
        animation.ReadFrame(ref fresh);
        Fresh = (int)fresh.Entries("Run", 1);
        if (Index == 0 || Index == 3)
        {
            animation.ReadFrame(ref _waiting);
            SinceWaiting = (int)_waiting.Entries("Run", 1);
        }
        if (Index == 1 || Index == 2)
        {
            animation.ReadFrame(ref _occasional);
            Sparse = (int)_occasional.Entries("Run", 2);
        }
        if (Index == 2)
        {
            animation.Stop();
        }
        else if (Name == "Rest")
        {
            animation.Play("Run", restart: true);
        }
    }

    protected override void OnLateUpdate(float deltaTime)
    {
        SpriteAnimation animation = Entity.SpriteAnimation;
        animation.ReadFrame(ref _callbacks);
        if (_callbacks.Index != Index || _callbacks.Position != Position || !_callbacks.Name.SequenceEqual(Name) ||
            _callbackHits != (ulong)Hits || _callbacks.Entries("Run", 3) != 0)
        {
            ++Unexpected;
        }
        _callbackHits = 0;
        _fixedInFrame = 0;
        ++LateReads;
        if (Index == 3 && Hits != 0)
        {
            long before = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < 64; ++i)
            {
                animation.ReadFrame(ref _callbacks);
                if (!_callbacks.Name.SequenceEqual(Name) || _callbacks.Entries("Run", 3) != 0)
                {
                    ++Unexpected;
                }
            }
            Bytes = GC.GetAllocatedBytesForCurrentThread() - before;
        }
    }
}

public sealed class SpriteAnimationProbe : ScriptBehaviour
{
    private Entity _reserved;
    private Entity _running;
    public int Updates;
    public long CopyId;
    public int DuringQuery = -1;
    public int Pending = -1;
    public int SurvivedWrite = -1;
    public string MissingDetail = "";
    public int Active = -1;
    public int ReservedStopped = -1;
    public int ReservedRunning = -1;
    public string BlankInQuery = "";
    public int BeforeSync = -1;
    public int AfterSync = -1;
    public string Missing = "";
    public string Empty = "";
    public string Error = "";

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        if (Updates == 1)
        {
            Error = ProbeSupport.Catch(CreateSprites);
        }
        else if (Updates == 2)
        {
            Active = Entity.SpriteAnimation.IsPlaying ? 1 : 0;
            ReservedStopped = _reserved.IsAlive && !_reserved.SpriteAnimation.IsPlaying ? 1 : 0;
            ReservedRunning = _running.SpriteAnimation.IsPlaying ? 1 : 0;
            SpriteAnimationData fresh = SpriteAnimationData.Default;
            fresh.Speed = 2.0f;
            _running.SetComponent(fresh);
            try
            {
                Entity.SpriteAnimation.Play("Unknown");
            }
            catch (ArgumentException e)
            {
                MissingDetail = e.Message;
            }
            Missing = ProbeSupport.Catch(() => Entity.SpriteAnimation.Play("Unknown"));
            Empty = ProbeSupport.Catch(() => Entity.SpriteAnimation.Play(""));
            Entity.SpriteAnimation.Stop();
            BeforeSync = Entity.SpriteAnimation.IsPlaying ? 1 : 0;
        }
        else if (Updates == 3)
        {
            AfterSync = Entity.SpriteAnimation.IsPlaying ? 1 : 0;
            SurvivedWrite = _running.SpriteAnimation.IsPlaying ? 1 : 0;
            _reserved.SpriteAnimation.Play("Run", restart: true);
        }
    }

    private void CreateSprites()
    {
        Sprite sprite = Sprite.Default;
        sprite.Texture = AssetRef<Conjure.TextureAsset>.Find("assets://hero.png");
        sprite.Texture.LoadBlocking();
        Entity.AddComponent(sprite);
        Entity.AddComponent(SpriteAnimationData.Default);
        Entity.SpriteAnimation.Play("Run");
        Pending = Entity.SpriteAnimation.IsPlaying ? 1 : 0;
        Entity.SetComponent(SpriteAnimationData.Default);
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            _reserved = Conjure.Entity.Create("Copy");
            CopyId = (long)_reserved.Id;
            _reserved.AddComponent(sprite);
            _reserved.AddComponent(SpriteAnimationData.Default);
            BlankInQuery = ProbeSupport.Catch(() => _reserved.SpriteAnimation.Play(" "));
            _reserved.SpriteAnimation.Play("Run");
            _reserved.SpriteAnimation.Stop();
            DuringQuery = _reserved.SpriteAnimation.IsPlaying ? 1 : 0;
            _running = Conjure.Entity.Create("Running");
            _running.AddComponent(sprite);
            _running.AddComponent(SpriteAnimationData.Default);
            _running.SpriteAnimation.Stop();
            _running.SpriteAnimation.Play("Run");
        }
    }
}
