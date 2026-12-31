using System.Numerics;
using System.Runtime.InteropServices;

namespace Conjure.Components;

// The native component layout check covers top-level fields. The nested settings have their own hash tests.
// Start with Default for the engine's initial values. A zero-initialised struct has different values.

// Mirrors renderer::exposure_mode.
/// <summary>
/// Metered (automatic) or fixed (manual) exposure.
/// </summary>
public enum ExposureMode : byte
{
    /// <summary>
    /// The exposure follows the scene's metered luminance between MinEv100 and MaxEv100.
    /// </summary>
    Automatic,

    /// <summary>
    /// The exposure is ManualEv100.
    /// </summary>
    Manual,
}

// Mirrors renderer::tonemap_operator.
/// <summary>
/// The curve that maps HDR to the display.
/// </summary>
public enum TonemapOperator : byte
{
    /// <summary>
    /// Fit bright colours to the screen with a film-like contrast curve.
    /// </summary>
    AcesFitted,

    /// <summary>
    /// Use ReinhardWhitePoint to choose which brightness reaches white.
    /// </summary>
    ReinhardExtended,

    /// <summary>
    /// Use the AgX contrast curve. Choose a colour style with AgxLook.
    /// </summary>
    AgX,

    /// <summary>
    /// No curve: values above 1 clip.
    /// </summary>
    None,
}

// Mirrors renderer::agx_look.
/// <summary>
/// The look of the AgX operator (TonemapOperator.AgX only).
/// </summary>
public enum AgxLook : byte
{
    /// <summary>
    /// Keep the neutral AgX colours.
    /// </summary>
    Default,

    /// <summary>
    /// Give the picture a warmer tint.
    /// </summary>
    Golden,

    /// <summary>
    /// Increase colour saturation and contrast.
    /// </summary>
    Punchy,
}

// Mirrors renderer::post_process_settings; 36 bytes.
/// <summary>
/// Exposure, bloom and the tonemap operator. The EV100 values (exposure value at ISO 100) lie in -16..24 with MaxEv100
/// at least MinEv100; ExposureCompensation is EV in -10..10, applies in both modes and brightens above 0 (1 doubles the
/// brightness, -1 halves it); the adaptation speeds are per second in 0..100; BloomIntensity is 0..1;
/// ReinhardWhitePoint is linear luminance in 1..100.
/// </summary>
[NativeStruct("conjure.renderer.post_process_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct PostProcessSettings
{
    /// <summary>
    /// The exposure value for manual mode. Raising it by 1 halves the brightness.
    /// </summary>
    public float ManualEv100;

    /// <summary>
    /// Brighten or darken the picture in either mode. Use 1 to double the brightness or -1 to halve it. Automatic
    /// exposure still stays between MinEv100 and MaxEv100.
    /// </summary>
    public float ExposureCompensation;

    /// <summary>
    /// How quickly automatic exposure adjusts when the scene gets brighter. Zero stops that adjustment.
    /// </summary>
    public float AdaptationSpeedUp;

    /// <summary>
    /// How quickly automatic exposure adjusts when the scene gets darker. Zero stops that adjustment.
    /// </summary>
    public float AdaptationSpeedDown;

    /// <summary>
    /// The lowest automatic exposure value. Lower it to let the camera brighten dark scenes more.
    /// </summary>
    public float MinEv100;

    /// <summary>
    /// The highest automatic exposure value. Raise it to let the camera darken bright scenes more.
    /// </summary>
    public float MaxEv100;

    /// <summary>
    /// How much glow to add around bright areas. Start at 0.04 and adjust in small steps.
    /// </summary>
    public float BloomIntensity;

    /// <summary>
    /// The brightness that reaches white with ReinhardExtended. Raise it to keep more highlight detail.
    /// </summary>
    public float ReinhardWhitePoint;

    /// <summary>
    /// Let the camera adapt to the light or keep a fixed exposure using ManualEv100.
    /// </summary>
    public ExposureMode Exposure;

    /// <summary>
    /// Choose how to fit the scene's range of brightness to the screen.
    /// </summary>
    public TonemapOperator Tonemap;

    /// <summary>
    /// The colour and contrast style to use when Tonemap is set to AgX.
    /// </summary>
    public AgxLook AgxLook;

    /// <summary>
    /// Add a glow around bright areas. The view needs a model or an environment for bloom.
    /// </summary>
    public NativeBool BloomEnabled;

    /// <summary>
    /// The engine's defaults: automatic exposure between EV100 -7 and 16 (manual 0, the EV 0 scale every scene the
    /// engine makes is lit at: a physically scaled scene, a ~100000 lux sun, sets about 12), no compensation,
    /// adaptation 3 per second up and 1 down, bloom on at 0.04, ACES fitted, the default AgX look, white point 4.
    /// </summary>
    public static PostProcessSettings Default => new PostProcessSettings
    {
        ManualEv100 = 0.0f,
        ExposureCompensation = 0.0f,
        AdaptationSpeedUp = 3.0f,
        AdaptationSpeedDown = 1.0f,
        MinEv100 = -7.0f,
        MaxEv100 = 16.0f,
        BloomIntensity = 0.04f,
        ReinhardWhitePoint = 4.0f,
        Exposure = ExposureMode.Automatic,
        Tonemap = TonemapOperator.AcesFitted,
        AgxLook = AgxLook.Default,
        BloomEnabled = true,
    };
}

// Mirrors renderer::shadow_settings; 28 bytes.
/// <summary>
/// The shadow settings every light and every view share. Distance is the metres the cascades cover (1..10000);
/// SplitLambda blends uniform (0) and logarithmic (1) splits; CasterPadding is metres toward the light (0..1000); the
/// PCF radius and the normal offset are texels (0..8); CascadeCount is 1..4. DefaultFilter is the filter of lights
/// whose filter is Default; Default itself is clamped to Pcf. Pad0 and Pad1 are padding: leave them 0.
/// </summary>
[NativeStruct("conjure.renderer.shadow_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct ShadowSettings
{
    /// <summary>
    /// How far directional shadows reach from the camera, in metres.
    /// </summary>
    public float Distance;

    /// <summary>
    /// Use 0 for even spacing between shadow regions or 1 to concentrate detail near the camera.
    /// </summary>
    public float SplitLambda;

    /// <summary>
    /// Extra distance towards a directional light, in metres. Raise it if tall objects lose their shadows.
    /// </summary>
    public float CasterPadding;

    /// <summary>
    /// How far Pcf shadows blur at their edges, from 0 to 8 pixels of the shadow map.
    /// </summary>
    public float PcfRadiusTexels;

    /// <summary>
    /// Raise it to remove dark stripes on lit surfaces, or lower it if shadows come loose from their objects. From 0
    /// to 8 pixels of the shadow map.
    /// </summary>
    public float NormalOffsetTexels;

    /// <summary>
    /// How many regions share the directional shadow distance, from 1 to 4. More regions keep distant shadows sharper
    /// and cost more.
    /// </summary>
    public uint CascadeCount;

    /// <summary>
    /// How to soften shadow edges on lights that use the default filter.
    /// </summary>
    public ShadowFilter DefaultFilter;

    /// <summary>
    /// Allow lights with shadows switched on to cast shadows.
    /// </summary>
    public NativeBool Enabled;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad0;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad1;

    /// <summary>
    /// The engine's defaults: shadows on over 100 m in 4 cascades, split lambda 0.7, caster padding 50 m, PCF with
    /// a 1.5 texel radius and a 1.5 texel normal offset.
    /// </summary>
    public static ShadowSettings Default => new ShadowSettings
    {
        Distance = 100.0f,
        SplitLambda = 0.7f,
        CasterPadding = 50.0f,
        PcfRadiusTexels = 1.5f,
        NormalOffsetTexels = 1.5f,
        CascadeCount = 4,
        DefaultFilter = ShadowFilter.Pcf,
        Enabled = true,
    };
}

// Mirrors renderer::ssao_settings; 16 bytes.
/// <summary>
/// Ground-truth ambient occlusion. Radius is metres (0.05..10); Intensity is the exponent on visibility (0..8);
/// Thickness is the horizon search's thickness heuristic (0..1). Pad0 to Pad2 are padding: leave them 0.
/// </summary>
[NativeStruct("conjure.renderer.ssao_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct SsaoSettings
{
    /// <summary>
    /// How far to look for objects that block ambient light, in metres.
    /// </summary>
    public float Radius;

    /// <summary>
    /// How much to darken corners and contact points. Start at 1 or use 0 for no darkening.
    /// </summary>
    public float Intensity;

    /// <summary>
    /// How much objects near the edge of the radius still darken a corner. Raise it for darker corners.
    /// </summary>
    public float Thickness;

    /// <summary>
    /// Dim ambient light where surfaces meet.
    /// </summary>
    public NativeBool Enabled;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad0;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad1;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad2;

    /// <summary>
    /// The engine's defaults: on, radius 1 m, intensity 1, thickness 0.5.
    /// </summary>
    public static SsaoSettings Default => new SsaoSettings
    {
        Radius = 1.0f,
        Intensity = 1.0f,
        Thickness = 0.5f,
        Enabled = true,
    };
}

// Mirrors renderer::render_settings_component; 100 bytes.
/// <summary>
/// The scene layer of the rendering settings, on any entity. Each set override flag makes the component a candidate for
/// that whole group (OverrideAntiAliasing for all three anti-aliasing fields together); per group the highest Priority
/// among the enabled candidates wins, a tie going to the lowest scene guid. A component with no flag set changes
/// nothing. Conjure.RenderSettings.Resolve reports the result. The anti-aliasing group's winner renders every view
/// unless a script has set Conjure.Rendering.AntiAliasing, which overrides it.
/// </summary>
[NativeComponent("conjure.renderer.render_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct RenderSettingsData : IComponent
{
    /// <summary>
    /// For each group this component overrides, the highest priority wins. Use different values to avoid ties.
    /// </summary>
    public int Priority;

    /// <summary>
    /// Use this scene's exposure, bloom, and tone mapping wherever a camera leaves them to the scene.
    /// </summary>
    public NativeBool OverridePostProcess;

    /// <summary>
    /// Use this component's shadow settings for all views of the scene.
    /// </summary>
    public NativeBool OverrideShadows;

    /// <summary>
    /// Use this scene's ambient occlusion wherever a camera leaves it to the scene.
    /// </summary>
    public NativeBool OverrideSsao;

    /// <summary>
    /// Use this scene's anti-aliasing settings for every view unless a script sets Rendering.AntiAliasing.
    /// </summary>
    public NativeBool OverrideAntiAliasing;

    /// <summary>
    /// Exposure, bloom, and tone mapping to use when OverridePostProcess is on.
    /// </summary>
    public PostProcessSettings PostProcess;

    /// <summary>
    /// How far shadows reach and how soft they look when OverrideShadows is on.
    /// </summary>
    public ShadowSettings Shadows;

    /// <summary>
    /// How much to darken corners and where objects meet when OverrideSsao is on.
    /// </summary>
    public SsaoSettings Ssao;

    /// <summary>
    /// How to smooth edges when OverrideAntiAliasing is on.
    /// </summary>
    public AntiAliasingSettings AntiAliasing;

    /// <summary>
    /// The engine's defaults: priority 0, no override, every group at its Default.
    /// </summary>
    public static RenderSettingsData Default => new RenderSettingsData
    {
        Priority = 0,
        OverridePostProcess = false,
        OverrideShadows = false,
        OverrideSsao = false,
        OverrideAntiAliasing = false,
        PostProcess = PostProcessSettings.Default,
        Shadows = ShadowSettings.Default,
        Ssao = SsaoSettings.Default,
        AntiAliasing = AntiAliasingSettings.Default,
    };
}

// Mirrors renderer::post_process_component; 60 bytes.
/// <summary>
/// The camera layer of the rendering settings, read only on an entity that carries CameraSettings. Each set override
/// flag replaces that whole group for the camera's view. Shadows are shared by every view and cannot be overridden
/// here. Pad0 and Pad1 are padding: leave them 0.
/// </summary>
[NativeComponent("conjure.renderer.post_process")]
[StructLayout(LayoutKind.Sequential)]
public struct PostProcessData : IComponent
{
    /// <summary>
    /// Replace the scene's exposure, bloom, and tone mapping together for this camera. PostProcess must be on in its
    /// CameraSettings.
    /// </summary>
    public NativeBool OverridePostProcess;

    /// <summary>
    /// Replace the scene's ambient occlusion settings for this camera. PostProcess must be on in its CameraSettings.
    /// </summary>
    public NativeBool OverrideSsao;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad0;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad1;

    /// <summary>
    /// Higher numbers apply later. This camera wins a tie with a Post Process Volume. Starts at zero.
    /// This does not change which camera shows the game.
    /// </summary>
    public int Priority;

    /// <summary>
    /// This camera's exposure, bloom, and tone mapping when OverridePostProcess is on.
    /// </summary>
    public PostProcessSettings PostProcess;

    /// <summary>
    /// This camera's ambient occlusion settings when OverrideSsao is on.
    /// </summary>
    public SsaoSettings Ssao;

    /// <summary>
    /// The engine's defaults: no override, both groups at their Default.
    /// </summary>
    public static PostProcessData Default => new PostProcessData
    {
        OverridePostProcess = false,
        OverrideSsao = false,
        PostProcess = PostProcessSettings.Default,
        Ssao = SsaoSettings.Default,
    };
}

/// <summary>
/// The boundary where a Post Process Volume reaches full strength.
/// </summary>
public enum VolumeShape : byte
{
    /// <summary>
    /// A box that rotates with its object. Size gives the full length along each local axis.
    /// </summary>
    Box,

    /// <summary>
    /// A sphere whose radius follows the object's largest absolute scale.
    /// </summary>
    Sphere,
}

/// <summary>
/// Changes the picture near this object. Start with Default, set the values you want, and turn on their
/// Override flags. Numbers fade outside the shape. Modes, looks, and switches change at half strength.
/// Higher priorities apply later. The camera's own PostProcessData wins ties for the groups it overrides.
/// </summary>
[NativeComponent("conjure.renderer.post_process_volume")]
[StructLayout(LayoutKind.Sequential)]
public struct PostProcessVolumeData : IComponent
{
    /// <summary>
    /// Use a box for a room or a sphere around a point of interest.
    /// </summary>
    public VolumeShape Shape;

    /// <summary>
    /// Full box dimensions in local metres. Use a positive size on all three axes.
    /// </summary>
    public Vector3 Size;

    /// <summary>
    /// Sphere radius in local metres. Use a positive value.
    /// </summary>
    public float Radius;

    /// <summary>
    /// The centre relative to the object, in local metres. It follows the object's rotation and scale.
    /// </summary>
    public Vector3 Offset;

    /// <summary>
    /// Higher priorities blend later. At equal priority the lowest scene GUID blends last.
    /// </summary>
    public int Priority;

    /// <summary>
    /// Distance in world metres outside the boundary over which the effect fades to zero. Use zero for a hard edge.
    /// </summary>
    public float FadeDistance;

    /// <summary>
    /// Let this volume change manual exposure.
    /// </summary>
    public NativeBool OverrideManualEv100;

    /// <summary>
    /// Fixed exposure in manual mode, from -16 to 24 EV100. Raising it by one halves the brightness.
    /// </summary>
    public float ManualEv100;

    /// <summary>
    /// Let this volume change exposure compensation.
    /// </summary>
    public NativeBool OverrideExposureCompensation;

    /// <summary>
    /// Brightness change in either mode, from -10 to 10 EV. Use -1 to halve brightness or 1 to double it.
    /// </summary>
    public float ExposureCompensation;

    /// <summary>
    /// Let this volume change adaptation to brighter light.
    /// </summary>
    public NativeBool OverrideAdaptationSpeedUp;

    /// <summary>
    /// How fast automatic exposure responds to brighter light, from 0 to 100 per second.
    /// </summary>
    public float AdaptationSpeedUp;

    /// <summary>
    /// Let this volume change adaptation to darker light.
    /// </summary>
    public NativeBool OverrideAdaptationSpeedDown;

    /// <summary>
    /// How fast automatic exposure responds to darker light, from 0 to 100 per second.
    /// </summary>
    public float AdaptationSpeedDown;

    /// <summary>
    /// Let this volume change the minimum automatic exposure value.
    /// </summary>
    public NativeBool OverrideMinEv100;

    /// <summary>
    /// Lower limit in automatic mode, from -16 to 24 EV100.
    /// </summary>
    public float MinEv100;

    /// <summary>
    /// Let this volume change the maximum automatic exposure value.
    /// </summary>
    public NativeBool OverrideMaxEv100;

    /// <summary>
    /// Upper limit in automatic mode, from -16 to 24 EV100. Keep it at least as high as MinEv100.
    /// </summary>
    public float MaxEv100;

    /// <summary>
    /// Let this volume change the strength of bloom.
    /// </summary>
    public NativeBool OverrideBloomIntensity;

    /// <summary>
    /// Strength of the glow when bloom is on, from 0 to 1.
    /// </summary>
    public float BloomIntensity;

    /// <summary>
    /// Let this volume change the Reinhard white point.
    /// </summary>
    public NativeBool OverrideReinhardWhitePoint;

    /// <summary>
    /// Brightness that reaches white with ReinhardExtended, from 1 to 100.
    /// </summary>
    public float ReinhardWhitePoint;

    /// <summary>
    /// Let this volume change the ambient occlusion radius.
    /// </summary>
    public NativeBool OverrideSsaoRadius;

    /// <summary>
    /// Distance in metres to search for nearby surfaces, from 0.05 to 10, when ambient occlusion is on.
    /// </summary>
    public float SsaoRadius;

    /// <summary>
    /// Let this volume change the strength of ambient occlusion.
    /// </summary>
    public NativeBool OverrideSsaoIntensity;

    /// <summary>
    /// Darkening around nearby surfaces when ambient occlusion is on, from 0 to 8.
    /// </summary>
    public float SsaoIntensity;

    /// <summary>
    /// Let this volume change the thickness used for ambient occlusion.
    /// </summary>
    public NativeBool OverrideSsaoThickness;

    /// <summary>
    /// How much surfaces near the search radius darken corners, from 0 to 1.
    /// </summary>
    public float SsaoThickness;

    /// <summary>
    /// Let this volume change the exposure mode.
    /// </summary>
    public NativeBool OverrideExposure;

    /// <summary>
    /// Choose between automatic and manual exposure.
    /// </summary>
    public ExposureMode Exposure;

    /// <summary>
    /// Let this volume change the tone mapping curve.
    /// </summary>
    public NativeBool OverrideTonemap;

    /// <summary>
    /// How bright colours fit onto the screen.
    /// </summary>
    public TonemapOperator Tonemap;

    /// <summary>
    /// Let this volume change the AgX look.
    /// </summary>
    public NativeBool OverrideAgxLook;

    /// <summary>
    /// Colour and contrast style when the curve is AgX.
    /// </summary>
    public AgxLook AgxLook;

    /// <summary>
    /// Let this volume change the bloom switch.
    /// </summary>
    public NativeBool OverrideBloomEnabled;

    /// <summary>
    /// Turn bloom on or off. The view needs a model or an environment for bloom.
    /// </summary>
    public NativeBool BloomEnabled;

    /// <summary>
    /// Let this volume change the ambient occlusion switch.
    /// </summary>
    public NativeBool OverrideSsaoEnabled;

    /// <summary>
    /// Turn ambient occlusion on or off for this view.
    /// </summary>
    public NativeBool SsaoEnabled;

    /// <summary>
    /// A two-metre box with a one-metre fade and no overrides. Its stored values match the engine defaults.
    /// </summary>
    public static PostProcessVolumeData Default => new PostProcessVolumeData
    {
        Shape = VolumeShape.Box,
        Size = new Vector3(2.0f),
        Radius = 1.0f,
        FadeDistance = 1.0f,
        ManualEv100 = PostProcessSettings.Default.ManualEv100,
        ExposureCompensation = PostProcessSettings.Default.ExposureCompensation,
        AdaptationSpeedUp = PostProcessSettings.Default.AdaptationSpeedUp,
        AdaptationSpeedDown = PostProcessSettings.Default.AdaptationSpeedDown,
        MinEv100 = PostProcessSettings.Default.MinEv100,
        MaxEv100 = PostProcessSettings.Default.MaxEv100,
        BloomIntensity = PostProcessSettings.Default.BloomIntensity,
        ReinhardWhitePoint = PostProcessSettings.Default.ReinhardWhitePoint,
        SsaoRadius = SsaoSettings.Default.Radius,
        SsaoIntensity = SsaoSettings.Default.Intensity,
        SsaoThickness = SsaoSettings.Default.Thickness,
        Exposure = PostProcessSettings.Default.Exposure,
        Tonemap = PostProcessSettings.Default.Tonemap,
        AgxLook = PostProcessSettings.Default.AgxLook,
        BloomEnabled = PostProcessSettings.Default.BloomEnabled,
        SsaoEnabled = SsaoSettings.Default.Enabled,
    };
}
