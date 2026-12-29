using System;
using System.Runtime.InteropServices;
using Conjure.Interop;

namespace Conjure;

// Mirrors renderer::post_anti_aliasing.
/// <summary>
/// The filter run on the tonemapped image of every view that post-processes.
/// </summary>
public enum PostAntiAliasing : byte
{
    /// <summary>
    /// No filter.
    /// </summary>
    None = 0,

    /// <summary>
    /// FXAA: a cheap edge filter that also smooths shading and alpha-test edges MSAA leaves; it softens pixel art.
    /// </summary>
    Fxaa = 1,
}

// Mirrors renderer::anti_aliasing_settings (12 bytes) and the native record conjure_anti_aliasing, which shares its
// layout.
/// <summary>
/// The anti-aliasing settings: the anti-aliasing of every view the renderer draws, Rendering.AntiAliasing's value and
/// the anti-aliasing group of RenderSettingsData. MSAA and the post filter are independent: either, both or neither can
/// be on. Pad0 to Pad2 are padding: leave them 0. A value built without .Default has a sample count of 0, which
/// Rendering.AntiAliasing refuses; start from Default.
/// </summary>
[NativeStruct("conjure.renderer.anti_aliasing_settings")]
[StructLayout(LayoutKind.Sequential)]
public struct AntiAliasingSettings
{
    /// <summary>
    /// The MSAA sample count: 1 (off), 2, 4 or 8. A count the GPU lacks renders with the largest one it has below
    /// it (Rendering.SupportedMsaaSampleCounts).
    /// </summary>
    public uint MsaaSampleCount;

    /// <summary>
    /// The filter run on the tonemapped image; views without post-processing skip it.
    /// </summary>
    public PostAntiAliasing Post;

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
    /// How much FXAA softens, in [0, 1]: 0 filters edges only (sharpest), 1 is the softest.
    /// </summary>
    public float FxaaSubpixel;

    /// <summary>
    /// The engine's defaults: one sample (MSAA off), no post filter, a sub-pixel amount of 0.75.
    /// </summary>
    public static AntiAliasingSettings Default => new AntiAliasingSettings
    {
        MsaaSampleCount = 1,
        Post = PostAntiAliasing.None,
        FxaaSubpixel = 0.75f,
    };
}

/// <summary>
/// The renderer's run-time settings: one value for every view, which a game's options menu sets above the project's
/// and the scene's. Main thread only: elsewhere every member asserts in Debug and Development builds and
/// logs an error, then AntiAliasing throws InvalidOperationException and SupportedMsaaSampleCounts answers 1.
/// </summary>
public static class Rendering
{
    /// <summary>
    /// The anti-aliasing in effect. Until it is set, that is the resolved anti-aliasing group of the last rendered
    /// frame: project.json "rendering.defaults.anti_aliasing", or the winning RenderSettingsData that overrides the
    /// group (RenderSettings.Resolve). Setting it applies from the next frame and overrides both layers until it is
    /// set again (in the editor, also until the play session ends: play.stop clears it); loading a scene keeps it,
    /// and nothing saves it (a game keeps its own options). The value read is the one in effect, not lowered to what
    /// the GPU supports. Without a renderer (rendering disabled) it reads the defaults (AntiAliasingSettings.Default)
    /// and a set has no effect. Throws ArgumentOutOfRangeException for a sample count other than 1, 2, 4 or 8, a Post
    /// outside the enum or an FxaaSubpixel that is not a number in [0, 1]; nothing changes then.
    /// </summary>
    public static unsafe AntiAliasingSettings AntiAliasing
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderingGetAntiAliasing, NativeFunction.RenderingGetAntiAliasing);
            AntiAliasingSettings value = default;
            int status = api->RenderingGetAntiAliasing(&value);
            NativeCheck.ThrowIfFailed(status, NativeFunction.RenderingGetAntiAliasing);
            return value;
        }
        set
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderingSetAntiAliasing, NativeFunction.RenderingSetAntiAliasing);
            // The rules live in one place, rendering_set_anti_aliasing, whose message names the field. The padding
            // bytes go as the caller left them: the entry ignores them.
            int status = api->RenderingSetAntiAliasing(&value);
            if (NativeCheck.Is(status, BindingStatus.InvalidArgument))
            {
                throw new ArgumentOutOfRangeException(nameof(value), NativeCheck.ReadLastError(out _));
            }
            NativeCheck.ThrowIfFailed(status, NativeFunction.RenderingSetAntiAliasing);
        }
    }

    /// <summary>
    /// The MSAA sample counts the GPU supports, as a mask whose bit value is the count (4 = 4x): 1 | 2 | 4 | 8 when
    /// all are. Bit 1 is always set; without a renderer it is 1 alone.
    /// </summary>
    public static unsafe int SupportedMsaaSampleCounts
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(
                api->RenderingSupportedMsaaSampleCounts, NativeFunction.RenderingSupportedMsaaSampleCounts);
            return (int)api->RenderingSupportedMsaaSampleCounts();
        }
    }
}
