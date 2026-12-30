using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Conjure.Components;

// The renderer component mirrors (docs/design/15_bindings.md 2.6, 02_renderer.md 4.2). Each struct restates the
// native one byte for byte: the [NativeComponent] mirrors are verified by their layout hash at first use, the
// nested [NativeStruct] ones by the [dotnet] hash test only. Units: metres, radians; light intensity is lux for a
// directional light and candela for point and spot lights. The engine registers the native types even without
// rendering; in a build without the renderer they resolve to id 0.

// Mirrors renderer::sprite_space.
/// <summary>
/// Where a sprite is drawn.
/// </summary>
public enum SpriteSpace : byte
{
    /// <summary>
    /// A world-space quad, drawn into the HDR target after the blended meshes.
    /// </summary>
    World,

    /// <summary>
    /// A pixel-space quad (origin top-left, y down), drawn after tonemapping.
    /// </summary>
    Screen,
}

// Mirrors renderer::projection_type.
/// <summary>
/// How a camera projects the scene: Perspective, where things shrink with distance, or Orthographic, where they
/// keep their size.
/// </summary>
public enum ProjectionType : byte
{
    /// <summary>
    /// Distant objects look smaller.
    /// </summary>
    Perspective,

    /// <summary>
    /// Objects stay the same size as they move away from the camera.
    /// </summary>
    Orthographic,
}

// Mirrors renderer::light_type.
/// <summary>
/// The kind of a light: Directional (parallel rays from far away, like the sun), Point (every direction from one
/// point) or Spot (a cone from one point).
/// </summary>
public enum LightType : byte
{
    Directional,
    Point,
    Spot,
}

/// <summary>
/// How a point light fades from its inner range to the edge of its reach.
/// </summary>
public enum LightAttenuation : byte
{
    /// <summary>
    /// Brightness falls with the square of the distance and fades to zero at the edge.
    /// </summary>
    Natural,

    /// <summary>
    /// Brightness fades smoothly at a rate set by Falloff.
    /// </summary>
    Smooth,
}

// Mirrors renderer::shadow_filter: the one definition of the enum in Conjure.Managed, which every mirror holding
// a filter uses.
/// <summary>
/// The per-light shadow filter. Default resolves to the project's default filter at render time.
/// </summary>
public enum ShadowFilter : byte
{
    /// <summary>
    /// Use the filter set in ShadowSettings.DefaultFilter. Choosing Default for that setting itself gives Pcf.
    /// </summary>
    Default,

    /// <summary>
    /// Keep shadow edges sharp.
    /// </summary>
    Hard,

    /// <summary>
    /// Soften shadow edges evenly.
    /// </summary>
    Pcf,

    /// <summary>
    /// Make a shadow softer as it gets farther from the object casting it.
    /// </summary>
    Pcss,
}

// 72 bytes.
/// <summary>
/// A sprite: a textured quad of Size metres (World) or pixels (Screen), tinted by Colour (linear RGBA) over the UvRect
/// (min u, min v, max u, max v in texture space; the default 0, 0, 1, 1 is the whole texture). Layer, then Order, sort
/// sprites.
/// </summary>
[NativeComponent("conjure.renderer.sprite")]
[StructLayout(LayoutKind.Sequential)]
public struct Sprite : IComponent
{
    public AssetRef<TextureAsset> Texture;
    public Vector4 UvRect;
    public Vector4 Colour;
    public Vector2 Size;
    public SpriteSpace Space;
    public short Layer;
    public short Order;

    /// <summary>
    /// The engine's defaults: no texture, the whole texture, white, 1 x 1, World.
    /// </summary>
    public static Sprite Default => new Sprite
    {
        UvRect = new Vector4(0.0f, 0.0f, 1.0f, 1.0f),
        Colour = Vector4.One,
        Size = Vector2.One,
        Space = SpriteSpace.World,
    };
}

// Mirrors the renderer::camera nested in renderer.camera; 20 bytes.
/// <summary>
/// A camera's projection. The vertical field of view (radians) applies to a perspective camera, OrthographicHeight
/// (metres visible vertically) to an orthographic one. NearPlane is in metres straight ahead. FarPlane is a distance
/// from the camera in perspective, in metres, and an object that reaches across it is drawn whole. An orthographic
/// camera measures FarPlane straight ahead, and cuts there.
/// </summary>
[NativeStruct("conjure.renderer.camera_data")]
[StructLayout(LayoutKind.Sequential)]
public struct CameraData
{
    /// <summary>
    /// Choose perspective for a sense of depth or orthographic for a flat view.
    /// </summary>
    public ProjectionType Projection;

    /// <summary>
    /// The angle from the bottom of the picture to the top, in radians. Applies to perspective cameras.
    /// </summary>
    public float VerticalFovRadians;

    /// <summary>
    /// The height of the world visible to an orthographic camera, in metres. Lower it to zoom in.
    /// </summary>
    public float OrthographicHeight;

    /// <summary>
    /// The nearest distance the camera shows, measured straight ahead in metres.
    /// </summary>
    public float NearPlane;

    /// <summary>
    /// The far limit in metres. A perspective camera can show a whole object across that limit. An orthographic
    /// camera cuts it there.
    /// </summary>
    public float FarPlane;

    /// <summary>
    /// The engine's defaults: perspective, 1.0472 rad (60 degrees), 10 m, near 0.1 m, far 1000 m.
    /// </summary>
    public static CameraData Default => new CameraData
    {
        Projection = ProjectionType.Perspective,
        VerticalFovRadians = 1.0472f,
        OrthographicHeight = 10.0f,
        NearPlane = 0.1f,
        FarPlane = 1000.0f,
    };
}

// 32 bytes.
/// <summary>
/// A camera. LayerMask selects the mesh layers it draws. Conjure.Camera.Main picks, among the cameras that are enabled,
/// not under a disabled ancestor and have a render world transform: IsMain cameras before the others, then the highest
/// Priority, then the first in world order. PostProcess false renders the view without post-processing. The
/// Conjure.Camera facade owns the short name.
/// </summary>
[NativeComponent("conjure.renderer.camera")]
[StructLayout(LayoutKind.Sequential)]
public struct CameraSettings : IComponent
{
    /// <summary>
    /// The camera's projection, viewing angle or height, and near and far limits.
    /// </summary>
    public CameraData CameraData;

    /// <summary>
    /// Which model layers this camera can see. Each bit selects one layer. Sprites ignore this mask.
    /// </summary>
    public uint LayerMask;

    /// <summary>
    /// Among cameras with the same IsMain setting, the highest number wins.
    /// </summary>
    public int Priority;

    /// <summary>
    /// Prefer this camera over cameras with IsMain switched off when choosing the game's view.
    /// </summary>
    public NativeBool IsMain;

    /// <summary>
    /// Turn off to skip exposure, bloom, tone mapping, ambient occlusion, and FXAA in this view.
    /// </summary>
    public NativeBool PostProcess;

    /// <summary>
    /// The engine's defaults: CameraData.Default, every layer, priority 0, main, post-processing on.
    /// </summary>
    public static CameraSettings Default => new CameraSettings
    {
        CameraData = CameraData.Default,
        LayerMask = 0xFFFFFFFFu,
        Priority = 0,
        IsMain = true,
        PostProcess = true,
    };
}

// Mirrors the 80-byte renderer::light nested in renderer.light. Pad0 is the runtime entityId, set only in the
// extraction's copy.
/// <summary>
/// A light's settings. Position is ignored: the engine places the light at its entity's world position. Direction is in
/// the entity's local space; the engine rotates it by the entity's world transform. Intensity is lux for Directional
/// and candela for Point and Spot; Range is metres; the cone angles are radians; SourceRadius (metres, an angular
/// radius for Directional) widens PCSS penumbrae; ShadowResolution requests an atlas tile of 256, 512 or 1024 texels.
/// Pad0 is reserved for the engine and never saved: leave it 0.
/// </summary>
[NativeStruct("conjure.renderer.light_data")]
[StructLayout(LayoutKind.Sequential)]
public struct LightData
{
    public LightType Type;
    public Vector3 Position;
    public Vector3 Direction;
    public Vector3 Colour;
    public float Intensity;
    public float Range;

    /// <summary>
    /// Distance in metres over which a point light keeps its brightness. Defaults to zero.
    /// The light uses at most Range.
    /// </summary>
    public float InnerRange;

    /// <summary>
    /// How a point light fades with distance. Defaults to Natural.
    /// </summary>
    public LightAttenuation Attenuation;

    /// <summary>
    /// How quickly a point light fades with Smooth attenuation, from 0.1 to 8. Higher values fade faster.
    /// </summary>
    public float Falloff;

    public float InnerConeRadians;
    public float OuterConeRadians;
    public float SourceRadius;
    public NativeBool CastsShadows;
    public ShadowFilter Filter;
    public ushort ShadowResolution;
    public uint Pad0;

    /// <summary>
    /// The engine's defaults: a white 10 cd point light pointing down, range 10 m, cones 0.4 / 0.6 rad, source
    /// 0.05 m, no shadows, the default filter, and a 512 tile. Attenuation is Natural, InnerRange is zero,
    /// and Falloff is 1.
    /// </summary>
    public static LightData Default => new LightData
    {
        Type = LightType.Point,
        Attenuation = LightAttenuation.Natural,
        Direction = new Vector3(0.0f, -1.0f, 0.0f),
        Colour = Vector3.One,
        Intensity = 10.0f,
        Range = 10.0f,
        InnerConeRadians = 0.4f,
        OuterConeRadians = 0.6f,
        SourceRadius = 0.05f,
        CastsShadows = false,
        Filter = ShadowFilter.Default,
        ShadowResolution = 512,
        InnerRange = 0.0f,
        Falloff = 1.0f,
    };
}

// 80 bytes.
/// <summary>
/// A light, shining from its entity; its settings are in LightData.
/// </summary>
[NativeComponent("conjure.renderer.light")]
[StructLayout(LayoutKind.Sequential)]
public struct Light : IComponent
{
    public LightData LightData;

    /// <summary>
    /// The engine's defaults (LightData.Default).
    /// </summary>
    public static Light Default => new Light { LightData = LightData.Default };
}

/// <summary>
/// Lights the scene with the sun and sky. Rotate the object to aim its local down axis along the rays.
/// Change a copy from GetComponent and pass it back with SetComponent. Use SetComponentEnabled to switch skies.
/// Among active Skylights, the lowest saved object ID wins. Objects without one follow in entity order.
/// Each setting stays within its range when you assign it. A number that is infinite or NaN takes its
/// default value, separately for each colour channel.
/// </summary>
[NativeComponent("conjure.renderer.skylight")]
[StructLayout(LayoutKind.Sequential)]
public struct Skylight : IComponent
{
    // LayoutHash reads these fields by name in declaration order. Keep the checks on the properties
    // so edits through writable queries have the same limits as edits made on a copy.
    private float sunSize;
    private float glow;
    private Vector3 colour;
    private float strength;
    private NativeBool shadows;
    private float air;
    private float haze;
    private float ozone;
    private Vector3 groundColour;
    private float horizonOffset;
    private float planetRadius;
    private Vector3 nightColour;
    private float nightStrength;
    private NativeBool dayClock;
    private float dayLength;

    private static readonly Skylight Initial = new Skylight
    {
        sunSize = 0.53f,
        glow = 0.0f,
        colour = Vector3.One,
        strength = 3.0f,
        shadows = true,
        air = 1.0f,
        haze = 1.0f,
        ozone = 1.0f,
        groundColour = new Vector3(0.2f),
        horizonOffset = 0.0f,
        planetRadius = 6371.0f,
        nightColour = new Vector3(0.12f, 0.24f, 0.60f),
        nightStrength = 0.04f,
        dayClock = false,
        dayLength = 10.0f,
    };

    /// <summary>Start here for the same settings as a new Skylight in the editor.</summary>
    public static Skylight Default => Initial;

    /// <summary>Width of the sun in degrees, from 0.01 to 90.</summary>
    public float SunSize
    {
        readonly get => sunSize;
        set => sunSize = Limit(value, 0.01f, 90.0f, Initial.sunSize);
    }

    /// <summary>Sun halo from 0 (off) to 10. Leaves lighting and reflections alone.</summary>
    public float Glow
    {
        readonly get => glow;
        set => glow = Limit(value, 0.0f, 10.0f, Initial.glow);
    }

    /// <summary>Tint of the sunlight and sky in linear red, green and blue, each from 0 to 1.</summary>
    public Vector3 Colour
    {
        readonly get => colour;
        set => colour = Tint(value, Initial.colour);
    }

    /// <summary>Brightness of the sun at noon in lux, from 0 to 100,000.</summary>
    public float Strength
    {
        readonly get => strength;
        set => strength = Limit(value, 0.0f, 100000.0f, Initial.strength);
    }

    /// <summary>Let the sun cast shadows.</summary>
    public bool Shadows
    {
        readonly get => shadows;
        set => shadows = value;
    }

    /// <summary>Amount of air, from 0 to 16. More air deepens the blue sky and reddens the sunset.</summary>
    public float Air
    {
        readonly get => air;
        set => air = Limit(value, 0.0f, 16.0f, Initial.air);
    }

    /// <summary>Haze around the sun, from 0 to 16. Raise it for a stronger glow.</summary>
    public float Haze
    {
        readonly get => haze;
        set => haze = Limit(value, 0.0f, 16.0f, Initial.haze);
    }

    /// <summary>Amount of ozone, from 0 to 16. More ozone gives twilight a deeper blue.</summary>
    public float Ozone
    {
        readonly get => ozone;
        set => ozone = Limit(value, 0.0f, 16.0f, Initial.ozone);
    }

    /// <summary>Tint below the horizon in linear red, green and blue, each from 0 to 1.</summary>
    public Vector3 GroundColour
    {
        readonly get => groundColour;
        set => groundColour = Tint(value, Initial.groundColour);
    }

    /// <summary>Degrees to raise the horizon, from -90 to 90. A higher horizon brings sunset earlier.</summary>
    public float HorizonOffset
    {
        readonly get => horizonOffset;
        set => horizonOffset = Limit(value, -90.0f, 90.0f, Initial.horizonOffset);
    }

    /// <summary>Radius of the planet in kilometres, from 1 to 1,000,000.</summary>
    public float PlanetRadius
    {
        readonly get => planetRadius;
        set => planetRadius = Limit(value, 1.0f, 1000000.0f, Initial.planetRadius);
    }

    /// <summary>Tint after twilight in linear red, green and blue, each from 0 to 1.</summary>
    public Vector3 NightColour
    {
        readonly get => nightColour;
        set => nightColour = Tint(value, Initial.nightColour);
    }

    /// <summary>Brightness of the night sky, from 0 to 1,000. Zero gives a black sky after twilight.</summary>
    public float NightStrength
    {
        readonly get => nightStrength;
        set => nightStrength = Limit(value, 0.0f, 1000.0f, Initial.nightStrength);
    }

    /// <summary>Rotate about local X in game time, even when another Skylight lights the scene.</summary>
    public bool DayClock
    {
        readonly get => dayClock;
        set => dayClock = value;
    }

    /// <summary>Game minutes per day, from 0.1 to 1440. The default is 10 minutes.</summary>
    public float DayLength
    {
        readonly get => dayLength;
        set => dayLength = Limit(value, 0.1f, 1440.0f, Initial.dayLength);
    }

    /// <summary>
    /// Read the hour from the object's rotation. Noon is the highest point of its circle, or the point
    /// towards world +Z if the axis is vertical. An invalid rotation reads as noon.
    /// </summary>
    public static float GetTimeOfDay(Transform sun) => Hour(sun.World.Rotation) ?? 12f;

    /// <summary>
    /// Turn the object to an hour from 0 to 24. Both ends mean midnight. The clock continues from there.
    /// A non-finite hour or invalid rotation leaves the object alone.
    /// </summary>
    public static void SetTimeOfDay(Transform sun, float hour)
    {
        if (!float.IsFinite(hour) || Hour(sun.World.Rotation) is not float current)
        {
            return;
        }
        float angle = (System.Math.Clamp(hour, 0f, 24f) - current) * (System.MathF.PI / 12f);
        Quaternion turn = Quaternion.CreateFromAxisAngle(Vector3.UnitX, angle);
        sun.Rotation = Quaternion.Normalize(sun.Rotation * turn);
    }

    private static float? Hour(Quaternion rotation)
    {
        float length = rotation.Length();
        if (!float.IsFinite(length) || length <= 1e-6f)
        {
            return null;
        }
        rotation = Quaternion.Normalize(rotation);
        Vector3 up = Vector3.Transform(Vector3.UnitY, rotation);
        Vector3 forward = Vector3.Transform(Vector3.UnitZ, rotation);
        float phase = up.Y * up.Y + forward.Y * forward.Y < 1e-12f
            ? System.MathF.Atan2(-forward.Z, up.Z)
            : System.MathF.Atan2(-forward.Y, up.Y);
        return (12f + phase * (12f / System.MathF.PI)) % 24f;
    }

    private static float Limit(float value, float low, float high, float initial) =>
        float.IsFinite(value) ? System.Math.Clamp(value, low, high) : initial;

    private static Vector3 Tint(Vector3 value, Vector3 initial) => new Vector3(
        Limit(value.X, 0.0f, 1.0f, initial.X),
        Limit(value.Y, 0.0f, 1.0f, initial.Y),
        Limit(value.Z, 0.0f, 1.0f, initial.Z));
}

/// <summary>
/// A pose or clip from the object's Sprite sheet. Frame and Clip are names on that sheet.
/// </summary>
[NativeComponent("conjure.renderer.sprite_animation")]
[StructLayout(LayoutKind.Sequential, Size = 24)]
public struct SpriteAnimationData : IComponent
{
    /// <summary>The still frame. Leave empty to show the first frame.</summary>
    public StringId Frame;
    /// <summary>The clip to play instead of the still frame.</summary>
    public StringId Clip;
    /// <summary>Playback multiplier from 0 (paused) to 16.</summary>
    public float Speed;
    /// <summary>Repeat instead of holding the last frame.</summary>
    public NativeBool Loop;

    /// <summary>Show the first frame and play clips on repeat at their normal speed.</summary>
    public static SpriteAnimationData Default => new SpriteAnimationData { Speed = 1.0f, Loop = NativeBool.True };
}

/// <summary>
/// Sprays particles around the object's local up axis. Once born, they move in world space.
/// Changing the seed or scheduled bursts restarts the spray.
/// For an even trail, move the object in OnFixedUpdate or use physics. OnUpdate may span several fixed steps.
/// </summary>
[NativeComponent("conjure.renderer.particle_emitter")]
[StructLayout(LayoutKind.Sequential)]
public struct ParticleEmitter : IComponent
{
    /// <summary>Draws this whole image on each particle. Leave it empty for a white square.</summary>
    public AssetRef<TextureAsset> Texture;
    /// <summary>Tints the image at birth. Lower the alpha to start transparent.</summary>
    public Vector4 StartColour;
    /// <summary>The tint particles fade towards. Zero alpha fades them out.</summary>
    public Vector4 EndColour;
    /// <summary>Accelerates living particles along world axes in metres per second squared.</summary>
    public Vector3 Gravity;
    /// <summary>Particles per second, in addition to bursts. Zero leaves only bursts and script calls.</summary>
    public float Rate;
    /// <summary>Particles to emit at the start and on each repeat. Zero turns scheduled bursts off.</summary>
    public uint BurstCount;
    /// <summary>Seconds between bursts. Zero fires only at the start.</summary>
    public float BurstInterval;
    /// <summary>How many seconds a new particle lives, before variation.</summary>
    public float Lifetime;
    /// <summary>Randomises each lifetime. At 0.25 it can be up to 25% shorter or longer.</summary>
    public float LifetimeVariation;
    /// <summary>Initial speed in metres per second, before variation.</summary>
    public float Speed;
    /// <summary>Randomises each speed. At 0.25 it can be up to 25% slower or faster.</summary>
    public float SpeedVariation;
    /// <summary>Cone half-angle in radians, from zero to pi.</summary>
    public float SpreadRadians;
    /// <summary>Width and height in metres at birth.</summary>
    public float StartSize;
    /// <summary>Width and height in metres at the end of life. Zero shrinks particles to a point.</summary>
    public float EndSize;
    /// <summary>Repeat the same spray with the same seed. Changing it restarts this emitter.</summary>
    public uint Seed;
    /// <summary>Maximum live particles here. New ones drop when this or the shared limit of 16,384 fills.</summary>
    public uint MaxParticles;
    /// <summary>Add light where particles overlap. Turn off for ordinary alpha blending.</summary>
    public NativeBool Additive;

    /// <summary>
    /// The engine's defaults, a small upward spray of fading white squares.
    /// </summary>
    public static ParticleEmitter Default => new ParticleEmitter
    {
        StartColour = Vector4.One,
        EndColour = new Vector4(1.0f, 1.0f, 1.0f, 0.0f),
        Gravity = new Vector3(0.0f, -3.0f, 0.0f),
        Rate = 20.0f,
        Lifetime = 1.0f,
        LifetimeVariation = 0.25f,
        Speed = 2.0f,
        SpeedVariation = 0.25f,
        SpreadRadians = 0.5235988f,
        StartSize = 0.15f,
        Seed = 1,
        MaxParticles = 256,
        Additive = true,
    };
}

/// <summary>The 64 local point slots saved with a Line.</summary>
[InlineArray(64)]
public struct LinePoints
{
    private Vector3 _element;
}

/// <summary>An unlit line. Use Entity.Line.SetPoints for a temporary path at runtime.</summary>
[NativeComponent("conjure.renderer.line")]
[StructLayout(LayoutKind.Sequential)]
public struct LineData : IComponent
{
    /// <summary>Leave empty for plain colour, or tint the material's base colour and texture.</summary>
    public AssetRef<MaterialAsset> Material;
    /// <summary>Linear colour at the start.</summary>
    public Vector4 StartColour;
    /// <summary>Linear colour at the end.</summary>
    public Vector4 EndColour;
    /// <summary>Full width in metres at the start.</summary>
    public float StartWidth;
    /// <summary>Full width in metres at the end.</summary>
    public float EndWidth;
    /// <summary>Draw on this sprite layer, after sprites with the same order.</summary>
    public short Layer;
    /// <summary>Draw higher values later, within the layer.</summary>
    public short Order;
    /// <summary>Use the world XY plane instead of facing each camera.</summary>
    public NativeBool Flat;
    /// <summary>Round the start of an open path.</summary>
    public NativeBool RoundStart;
    /// <summary>Round the end of an open path.</summary>
    public NativeBool RoundEnd;
    /// <summary>Join the last point to the first instead of drawing caps.</summary>
    public NativeBool Closed;
    /// <summary>How many saved points to draw, up to 64.</summary>
    public uint PointCount;
    /// <summary>Local positions in drawing order.</summary>
    public LinePoints Points;

    /// <summary>An open, white line one metre long and five centimetres wide.</summary>
    public static LineData Default
    {
        get
        {
            LineData line = new LineData
            {
                StartColour = Vector4.One,
                EndColour = Vector4.One,
                StartWidth = 0.05f,
                EndWidth = 0.05f,
                PointCount = 2,
            };
            line.Points[1] = Vector3.UnitX;
            return line;
        }
    }
}

/// <summary>
/// A strip behind a moving object. Keeps the latest 256 samples in world space.
/// Switching off the component or object removes the strip. Turn off Emitting to fade it out.
/// </summary>
[NativeComponent("conjure.renderer.trail")]
[StructLayout(LayoutKind.Sequential)]
public struct TrailData : IComponent
{
    /// <summary>Leave empty for plain colour, or tint the material's base colour and texture.</summary>
    public AssetRef<MaterialAsset> Material;
    /// <summary>Linear colour at birth.</summary>
    public Vector4 StartColour;
    /// <summary>Linear colour at expiry.</summary>
    public Vector4 EndColour;
    /// <summary>Full width in metres at birth.</summary>
    public float StartWidth;
    /// <summary>Full width in metres at expiry.</summary>
    public float EndWidth;
    /// <summary>Draw on this sprite layer, after sprites with the same order.</summary>
    public short Layer;
    /// <summary>Draw higher values later, within the layer.</summary>
    public short Order;
    /// <summary>Use the world XY plane instead of facing each camera.</summary>
    public NativeBool Flat;
    /// <summary>Round the start of an open path.</summary>
    public NativeBool RoundStart;
    /// <summary>Round the end of an open path.</summary>
    public NativeBool RoundEnd;
    /// <summary>Leave new points as the object moves. Existing points age either way.</summary>
    public NativeBool Emitting;
    /// <summary>Seconds before each sample expires.</summary>
    public float Lifetime;
    /// <summary>Minimum distance in metres between samples.</summary>
    public float MinDistance;

    /// <summary>A white strip that tapers and fades over one second.</summary>
    public static TrailData Default => new TrailData
    {
        StartColour = Vector4.One,
        EndColour = new Vector4(1.0f, 1.0f, 1.0f, 0.0f),
        StartWidth = 0.05f,
        Emitting = true,
        Lifetime = 1.0f,
        MinDistance = 0.05f,
    };
}
