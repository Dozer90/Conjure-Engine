using System.Runtime.InteropServices;

namespace Conjure.Components;

// The rendering-settings mirrors (render-settings design 3.5, 02_renderer.md 4.2): three of the four settings groups
// (the fourth, Conjure.AntiAliasingSettings, lives beside Conjure.Rendering) and the two components that override
// them. Each struct restates the native one byte for byte. The two components are verified by their layout hash at
// first use; the nested groups ([NativeStruct]) only by the [dotnet] hash test, because a component's layout hash
// covers its top-level fields only. Overrides are all or nothing per group: a set override flag replaces that whole
// group of the layer below. Each Default is the native default, and an override built from a struct without
// .Default carries zeros the renderer clamps (a white point of 0 becomes 1). In a build without the renderer the two
// components are not registered and resolve to id 0.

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
    AcesFitted,
    ReinhardExtended,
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
    Default,
    Golden,
    Punchy,
}

// Mirrors renderer::post_process_settings.
/// <summary>
/// Exposure, bloom and the tonemap operator (the conjure.renderer.post_process_settings struct, 36 bytes). The EV100
/// values (exposure value at ISO 100) lie in -16..24 with MaxEv100 at least MinEv100; ExposureCompensation is EV in
/// -10..10 and applies in both modes; the adaptation speeds are per second in 0..100; BloomIntensity is 0..1;
/// ReinhardWhitePoint is linear luminance in 1..100.
/// </summary>
[NativeStruct("conjure.renderer.post_process_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct PostProcessSettings
{
    public float ManualEv100;
    public float ExposureCompensation;
    public float AdaptationSpeedUp;
    public float AdaptationSpeedDown;
    public float MinEv100;
    public float MaxEv100;
    public float BloomIntensity;
    public float ReinhardWhitePoint;
    public ExposureMode Exposure;
    public TonemapOperator Tonemap;
    public AgxLook AgxLook;
    public NativeBool BloomEnabled;

    /// <summary>
    /// The native defaults: automatic exposure between EV100 -10 and 16 (manual 12), no compensation, adaptation
    /// 3 per second up and 1 down, bloom on at 0.04, ACES fitted, the default AgX look, white point 4.
    /// </summary>
    public static PostProcessSettings Default => new PostProcessSettings
    {
        ManualEv100 = 12.0f,
        ExposureCompensation = 0.0f,
        AdaptationSpeedUp = 3.0f,
        AdaptationSpeedDown = 1.0f,
        MinEv100 = -10.0f,
        MaxEv100 = 16.0f,
        BloomIntensity = 0.04f,
        ReinhardWhitePoint = 4.0f,
        Exposure = ExposureMode.Automatic,
        Tonemap = TonemapOperator.AcesFitted,
        AgxLook = AgxLook.Default,
        BloomEnabled = true,
    };
}

// Mirrors renderer::shadow_settings.
/// <summary>
/// The shadow settings every light and every view share (the conjure.renderer.shadow_settings struct, 28 bytes).
/// Distance is the metres the cascades cover (1..10000); SplitLambda blends uniform (0) and logarithmic (1) splits;
/// CasterPadding is metres toward the light (0..1000); the PCF radius and the normal offset are texels (0..8);
/// CascadeCount is 1..4. DefaultFilter is the filter of lights whose filter is Default; Default itself is clamped to
/// Pcf. Pad0 and Pad1 are native padding: leave them 0.
/// </summary>
[NativeStruct("conjure.renderer.shadow_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct ShadowSettings
{
    public float Distance;
    public float SplitLambda;
    public float CasterPadding;
    public float PcfRadiusTexels;
    public float NormalOffsetTexels;
    public uint CascadeCount;
    public ShadowFilter DefaultFilter;
    public NativeBool Enabled;
    public byte Pad0;
    public byte Pad1;

    /// <summary>
    /// The native defaults: shadows on over 100 m in 4 cascades, split lambda 0.7, caster padding 50 m, PCF with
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

// Mirrors renderer::ssao_settings.
/// <summary>
/// Ground-truth ambient occlusion (the conjure.renderer.ssao_settings struct, 16 bytes).
/// Radius is metres (0.05..10); Intensity is the exponent on visibility (0..8); Thickness is the horizon search's
/// thickness heuristic (0..1). Pad0 to Pad2 are native padding: leave them 0.
/// </summary>
[NativeStruct("conjure.renderer.ssao_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct SsaoSettings
{
    public float Radius;
    public float Intensity;
    public float Thickness;
    public NativeBool Enabled;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;

    /// <summary>
    /// The native defaults: on, radius 1 m, intensity 1, thickness 0.5.
    /// </summary>
    public static SsaoSettings Default => new SsaoSettings
    {
        Radius = 1.0f,
        Intensity = 1.0f,
        Thickness = 0.5f,
        Enabled = true,
    };
}

// Mirrors renderer::render_settings_component.
/// <summary>
/// The scene layer of the rendering settings, on any entity (the conjure.renderer.render_settings component,
/// 100 bytes). Each set override flag makes the component a candidate for that whole
/// group (OverrideAntiAliasing for all three anti-aliasing fields together); per group the highest Priority among
/// the enabled candidates wins, a tie going to the lowest scene guid. A component with no flag set changes nothing.
/// Conjure.RenderSettings.Resolve reports the result. The anti-aliasing group's winner renders every view unless a
/// script has set Conjure.Rendering.AntiAliasing, which overrides it.
/// </summary>
[NativeComponent("conjure.renderer.render_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct RenderSettingsData : IComponent
{
    public int Priority;
    public NativeBool OverridePostProcess;
    public NativeBool OverrideShadows;
    public NativeBool OverrideSsao;
    public NativeBool OverrideAntiAliasing;
    public PostProcessSettings PostProcess;
    public ShadowSettings Shadows;
    public SsaoSettings Ssao;
    public AntiAliasingSettings AntiAliasing;

    /// <summary>
    /// The native defaults: priority 0, no override, every group at its Default.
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

// Mirrors renderer::post_process_component.
/// <summary>
/// The camera layer of the rendering settings (the conjure.renderer.post_process component, 56 bytes), read only
/// on an entity that carries CameraSettings. Each set override flag replaces that
/// whole group for the camera's view. Shadows are shared by every view and cannot be overridden here. Pad0 and Pad1
/// are native padding: leave them 0.
/// </summary>
[NativeComponent("conjure.renderer.post_process")]
[StructLayout(LayoutKind.Sequential)]
public struct PostProcessData : IComponent
{
    public NativeBool OverridePostProcess;
    public NativeBool OverrideSsao;
    public byte Pad0;
    public byte Pad1;
    public PostProcessSettings PostProcess;
    public SsaoSettings Ssao;

    /// <summary>
    /// The native defaults: no override, both groups at their Default.
    /// </summary>
    public static PostProcessData Default => new PostProcessData
    {
        OverridePostProcess = false,
        OverrideSsao = false,
        PostProcess = PostProcessSettings.Default,
        Ssao = SsaoSettings.Default,
    };
}
