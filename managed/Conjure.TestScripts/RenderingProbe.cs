using System;
using Conjure;
using Conjure.Runtime;

namespace Conjure.TestScripts;

// The probe of the Rendering facade (wave 3 anti-aliasing 3.6, 8 [dotnet]), driven by
// tests/bindings/test_bindings_managed.cpp inside a headless engine whose renderer runs on the null device. A value
// is reported as "count,post,sub-pixel in thousandths" (ProbeSupport.Thousandths) and an exception as "Type:
// message" (ProbeSupport.CatchWithMessage). The probe works in its first two updates.

/// <summary>
/// In its first update, before any frame rendered, records Rendering.AntiAliasing (the renderer's created value). In
/// its second, after one frame rendered the scene's anti-aliasing group, records the value in effect again; then sets
/// Rendering.AntiAliasing to 4 samples, FXAA and sub-pixel 0.5 and reads it back; then tries five values
/// native refuses (sample count 3, the largest sample count a uint holds, AntiAliasingSettings without .Default, whose
/// count is 0, a Post outside the enum, a NaN sub-pixel amount), recording each exception and the value read after
/// it; then records Rendering.SupportedMsaaSampleCounts.
/// </summary>
public sealed class RenderingProbe : ScriptBehaviour
{
    public string Initial = "";
    public string SceneInEffect = "";
    public string AfterSet = "";
    public string CountThree = "";
    public string AfterCountThree = "";
    public string HugeCount = "";
    public string AfterHugeCount = "";
    public string ZeroCount = "";
    public string AfterZeroCount = "";
    public string PostOutsideEnum = "";
    public string AfterPostOutsideEnum = "";
    public string SubpixelNaN = "";
    public string AfterSubpixelNaN = "";
    public int Supported = -1;
    public string Errors = "";
    public int Ran;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 1)
        {
            return;
        }
        Ran++;
        try
        {
            if (Ran == 1)
            {
                Initial = Describe(Rendering.AntiAliasing);
                return;
            }
            SceneInEffect = Describe(Rendering.AntiAliasing);
            AntiAliasingSettings accepted = AntiAliasingSettings.Default;
            accepted.MsaaSampleCount = 4;
            accepted.Post = PostAntiAliasing.Fxaa;
            accepted.FxaaSubpixel = 0.5f;
            Rendering.AntiAliasing = accepted;
            AfterSet = Describe(Rendering.AntiAliasing);

            AntiAliasingSettings refused = accepted;
            refused.MsaaSampleCount = 3;
            CountThree = ProbeSupport.CatchWithMessage(() => Rendering.AntiAliasing = refused);
            AfterCountThree = Describe(Rendering.AntiAliasing);

            refused = accepted;
            refused.MsaaSampleCount = uint.MaxValue;
            HugeCount = ProbeSupport.CatchWithMessage(() => Rendering.AntiAliasing = refused);
            AfterHugeCount = Describe(Rendering.AntiAliasing);

            refused = new AntiAliasingSettings();
            ZeroCount = ProbeSupport.CatchWithMessage(() => Rendering.AntiAliasing = refused);
            AfterZeroCount = Describe(Rendering.AntiAliasing);

            refused = accepted;
            refused.Post = (PostAntiAliasing)7;
            PostOutsideEnum = ProbeSupport.CatchWithMessage(() => Rendering.AntiAliasing = refused);
            AfterPostOutsideEnum = Describe(Rendering.AntiAliasing);

            refused = accepted;
            refused.FxaaSubpixel = float.NaN;
            SubpixelNaN = ProbeSupport.CatchWithMessage(() => Rendering.AntiAliasing = refused);
            AfterSubpixelNaN = Describe(Rendering.AntiAliasing);

            Supported = Rendering.SupportedMsaaSampleCounts;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private static string Describe(AntiAliasingSettings value) =>
        value.MsaaSampleCount + "," + (int)value.Post + "," + ProbeSupport.Thousandths(value.FxaaSubpixel);
}
