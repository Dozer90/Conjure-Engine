using System;
using Conjure.Components;
using Conjure.Interop;
using Conjure.Runtime;

namespace Conjure;

// Mirrors renderer::render_settings_source.
/// <summary>
/// The layer a resolved settings group came from.
/// </summary>
public enum RenderSettingsSource : byte
{
    /// <summary>
    /// The project defaults (project.json "rendering.defaults", engine defaults for the keys it leaves out).
    /// </summary>
    Project = 0,

    /// <summary>
    /// The winning RenderSettingsData of the scene for that group.
    /// </summary>
    Scene = 1,

    /// <summary>
    /// The camera's PostProcessData.
    /// </summary>
    Camera = 2,

    /// <summary>
    /// Local Post Process Volumes changed this group at the camera's position.
    /// </summary>
    Volume = 3,
}

/// <summary>
/// The rendering settings of the project, scene, volume, and camera layers, with each group's source and whether
/// the scene layer's choice of that group was a tie. They are the settings in effect, except the anti-aliasing group
/// while a script has set Rendering.AntiAliasing (see AntiAliasing). Local volumes blend towards targets
/// within each field's allowed range. Other configured values are reported before the renderer clamps them.
/// </summary>
public readonly struct ResolvedRenderSettings
{
    internal ResolvedRenderSettings(in RenderSettingsData settings, uint sources)
    {
        PostProcess = settings.PostProcess;
        Shadows = settings.Shadows;
        Ssao = settings.Ssao;
        AntiAliasing = settings.AntiAliasing;
        PostProcessSource = (RenderSettingsSource)(sources & SourceMask);
        ShadowsSource = (RenderSettingsSource)((sources >> ShadowsShift) & SourceMask);
        SsaoSource = (RenderSettingsSource)((sources >> SsaoShift) & SourceMask);
        AntiAliasingSource = (RenderSettingsSource)((sources >> AntiAliasingShift) & SourceMask);
        PostProcessDisabled = (sources & PostProcessDisabledBit) != 0;
        PostProcessAmbiguous = (sources & PostProcessAmbiguousBit) != 0;
        ShadowsAmbiguous = (sources & ShadowsAmbiguousBit) != 0;
        SsaoAmbiguous = (sources & SsaoAmbiguousBit) != 0;
        AntiAliasingAmbiguous = (sources & AntiAliasingAmbiguousBit) != 0;
    }

    public PostProcessSettings PostProcess { get; }

    public ShadowSettings Shadows { get; }

    public SsaoSettings Ssao { get; }

    /// <summary>
    /// The anti-aliasing group of the project and scene layers (a camera has none), which every view renders
    /// unless a script has set Rendering.AntiAliasing: that override wins and Rendering.AntiAliasing reads it.
    /// </summary>
    public AntiAliasingSettings AntiAliasing { get; }

    public RenderSettingsSource PostProcessSource { get; }

    public RenderSettingsSource ShadowsSource { get; }

    public RenderSettingsSource SsaoSource { get; }

    /// <summary>
    /// Project or Scene. All cameras share this group.
    /// </summary>
    public RenderSettingsSource AntiAliasingSource { get; }

    /// <summary>
    /// The camera turns post-processing off (CameraSettings.PostProcess false): PostProcess and Ssao are what is
    /// configured, but the view renders without post-processing and without ambient occlusion.
    /// </summary>
    public bool PostProcessDisabled { get; }

    /// <summary>
    /// Two or more scene components override the post-process group at its top priority; the lowest scene guid
    /// won. Reported for the scene layer, also when the camera replaced the group.
    /// </summary>
    public bool PostProcessAmbiguous { get; }

    /// <summary>
    /// As PostProcessAmbiguous, for the shadows group.
    /// </summary>
    public bool ShadowsAmbiguous { get; }

    /// <summary>
    /// As PostProcessAmbiguous, for the ambient occlusion group.
    /// </summary>
    public bool SsaoAmbiguous { get; }

    /// <summary>
    /// As PostProcessAmbiguous, for the anti-aliasing group.
    /// </summary>
    public bool AntiAliasingAmbiguous { get; }

    // The outSources bits of render_resolve_settings (render-settings design 3.5, anti-aliasing design 2.5).
    private const uint SourceMask = 0x3u;
    private const int ShadowsShift = 2;
    private const int SsaoShift = 4;
    private const int AntiAliasingShift = 6;
    private const uint PostProcessDisabledBit = 1u << 8;
    private const uint PostProcessAmbiguousBit = 1u << 9;
    private const uint ShadowsAmbiguousBit = 1u << 10;
    private const uint SsaoAmbiguousBit = 1u << 11;
    private const uint AntiAliasingAmbiguousBit = 1u << 12;
}

/// <summary>
/// The rendering settings the renderer applies, resolved now through render_resolve_settings: the project
/// defaults, then per group the scene's winning RenderSettingsData (the highest Priority among the enabled ones
/// that override the group, a tie going to the lowest scene guid), then for Resolve(camera) the local volumes,
/// the camera's PostProcessData groups, and its CameraSettings.PostProcess switch. Anti-aliasing is shared,
/// and a value set through Rendering.AntiAliasing replaces it in the picture (not in this report). Changes made by
/// SetComponent earlier in the frame are included. An AddComponent made inside an open ComponentQuery scope, and a
/// SetComponent on an entity created in it, are applied when the scope ends and are seen by Resolve only after that.
/// Seed a new override from it, so ticking an override flag does not change the picture:
///
///   ResolvedRenderSettings now = RenderSettings.Resolve(camera);
///   PostProcessData pp = new PostProcessData { PostProcess = now.PostProcess, Ssao = now.Ssao };
///   pp.OverridePostProcess = true;
///   pp.PostProcess.ExposureCompensation = 2.0f;
///   camera.AddComponent(pp);
///
/// Failures: EntityNotAliveException for a dead or null camera; InvalidOperationException when the camera entity
/// has no CameraSettings, or off the main thread; NotSupportedException in a build without the renderer or when
/// the engine publishes no project rendering defaults.
/// </summary>
public static class RenderSettings
{
    /// <summary>
    /// The project and scene settings before local volumes and camera overrides.
    /// </summary>
    public static ResolvedRenderSettings Resolve() => ResolveNative(0);

    /// <summary>
    /// Sample enabled Post Process Volumes at the camera's current world position, including moves and edits
    /// already made this frame. A changed group reports Volume until the camera replaces it with PostProcessData.
    /// PostProcessDisabled tells you when the camera skips the configured effects.
    /// </summary>
    public static ResolvedRenderSettings Resolve(Entity camera)
    {
        if (camera.Id == 0)
        {
            throw new EntityNotAliveException(
                "RenderSettings.Resolve: the camera is the null entity (Resolve() gives the scene level)");
        }
        return ResolveNative(camera.Id);
    }

    private static readonly int ImageSize = LayoutHash.ManagedSizeOf(typeof(RenderSettingsData));
    private static readonly ulong ImageLayoutHash = LayoutHash.ComputeFor(typeof(RenderSettingsData));

    private static unsafe ResolvedRenderSettings ResolveNative(ulong camera)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderResolveSettings, NativeFunction.RenderResolveSettings);
        RenderSettingsData image = default;
        uint sources = 0;
        int status = api->RenderResolveSettings(camera, &image, ImageSize, ImageLayoutHash, &sources);
        if (NativeCheck.Is(status, BindingStatus.ComponentMissing))
        {
            // A missing camera is a wrong use of this entity, as GetComponent reports a missing component.
            throw new InvalidOperationException(NativeCheck.ReadLastError(out _));
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.RenderResolveSettings);
        return new ResolvedRenderSettings(image, sources);
    }
}
