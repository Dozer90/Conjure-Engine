using System;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The filter run on the tonemapped image of every view that post-processes (renderer::post_anti_aliasing).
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

/// <summary>
/// The anti-aliasing of every view the renderer draws. MSAA and the post filter are independent: either, both or
/// neither can be on.
/// </summary>
public struct AntiAliasingSettings
{
    /// <summary>
    /// The MSAA sample count: 1 (off), 2, 4 or 8. A count the GPU lacks renders with the largest one it has below
    /// it (Rendering.SupportedMsaaSampleCounts).
    /// </summary>
    public int MsaaSampleCount;

    /// <summary>
    /// The filter run on the tonemapped image; views without post-processing skip it.
    /// </summary>
    public PostAntiAliasing Post;

    /// <summary>
    /// How much FXAA softens, in [0, 1]: 0 filters edges only (sharpest), 1 is the softest.
    /// </summary>
    public float FxaaSubpixel;
}

/// <summary>
/// The renderer's settings that are renderer state rather than scene state: one value for every view, which a
/// game's options menu sets. Main thread only: elsewhere every member asserts in Debug and Development builds and
/// logs an error, then AntiAliasing throws InvalidOperationException and SupportedMsaaSampleCounts answers 1.
/// </summary>
public static class Rendering
{
    /// <summary>
    /// The anti-aliasing in effect: project.json "rendering.anti_aliasing" until something sets it. Setting it
    /// applies from the next frame and overrides the project's value until something sets it again; loading a scene
    /// keeps it, and nothing saves it (a game keeps its own options). The value read is
    /// the one set, not lowered to what the GPU supports. Without a renderer (rendering disabled) it reads the
    /// defaults (1 sample, no post filter, sub-pixel 0.75) and a set has no effect. Throws
    /// ArgumentOutOfRangeException for a sample count other than 1, 2, 4 or 8, a Post outside the enum or an
    /// FxaaSubpixel that is not a number in [0, 1]; nothing changes then.
    /// </summary>
    public static unsafe AntiAliasingSettings AntiAliasing
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderingGetAntiAliasing, NativeFunction.RenderingGetAntiAliasing);
            AntiAliasingData record = default;
            int status = api->RenderingGetAntiAliasing(&record);
            NativeCheck.ThrowIfFailed(status, NativeFunction.RenderingGetAntiAliasing);
            return new AntiAliasingSettings
            {
                MsaaSampleCount = (int)record.MsaaSampleCount,
                Post = (PostAntiAliasing)record.Post,
                FxaaSubpixel = record.FxaaSubpixel,
            };
        }
        set
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->RenderingSetAntiAliasing, NativeFunction.RenderingSetAntiAliasing);
            // A negative count becomes a count far above 8, which native refuses as it refuses any other: the
            // rules live in one place, rendering_set_anti_aliasing, whose message names the field.
            AntiAliasingData record = new AntiAliasingData
            {
                MsaaSampleCount = unchecked((uint)value.MsaaSampleCount),
                Post = (byte)value.Post,
                FxaaSubpixel = value.FxaaSubpixel,
            };
            int status = api->RenderingSetAntiAliasing(&record);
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
