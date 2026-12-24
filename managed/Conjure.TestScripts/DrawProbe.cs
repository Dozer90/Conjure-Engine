using System;
using System.Numerics;
using Conjure;

namespace Conjure.TestScripts;

/// <summary>
/// Draws one line from the origin to +X and one label of Label above the origin through Diagnostics.Draw in every
/// update, each for Seconds (0 = this frame only): the engine-level debug drawing test counts the vertices the
/// renderer's extraction expands from them.
/// </summary>
public sealed class DrawProbe : ScriptBehaviour
{
    public string Label = "-";
    public float Seconds;
    public int Updates;

    protected override void OnUpdate(float deltaTime)
    {
        Diagnostics.Draw.Line(Vector3.Zero, Vector3.UnitX, Color.White, Seconds);
        Diagnostics.Draw.Text(new Vector3(0.0f, 1.0f, 0.0f), Label, Color.White, Seconds);
        ++Updates;
    }
}

/// <summary>
/// Exercises the colour checks before packing and the native rotation error through the script facade.
/// </summary>
public sealed class DrawValidationProbe : ScriptBehaviour
{
    public string Line = "";
    public string Box = "";
    public string Sphere = "";
    public string Text = "";
    public string Rotation = "";
    public long Clamped;
    public long AllocatedBytes = -1;

    protected override void OnUpdate(float deltaTime)
    {
        if (AllocatedBytes >= 0)
        {
            return;
        }
        Line = Refused(() => Diagnostics.Draw.Line(Vector3.Zero, Vector3.One, new Color(float.NaN, 1, 1)));
        Box = Refused(() => Diagnostics.Draw.Box(
            Vector3.Zero, Vector3.One, Quaternion.Identity, new Color(1, float.PositiveInfinity, 1)));
        Sphere = Refused(() => Diagnostics.Draw.Sphere(Vector3.Zero, 1, new Color(1, 1, float.NegativeInfinity)));
        Text = Refused(() => Diagnostics.Draw.Text(Vector3.Zero, "X", new Color(1, 1, 1, float.NaN)));
        Rotation = Refused(() => Diagnostics.Draw.Box(Vector3.Zero, Vector3.One, default, Color.White));
        Clamped = Diagnostics.Draw.Pack(new Color(-1, 0.5f, 2, 3));

        Diagnostics.Draw.Line(Vector3.Zero, Vector3.UnitX, Color.White);
        long before = GC.GetAllocatedBytesForCurrentThread();
        for (int index = 0; index < 10000; ++index)
        {
            Diagnostics.Draw.Line(Vector3.Zero, Vector3.UnitX, Color.White);
        }
        AllocatedBytes = GC.GetAllocatedBytesForCurrentThread() - before;
    }

    private static string Refused(Action draw)
    {
        try
        {
            draw();
            return "accepted";
        }
        catch (ArgumentException exception)
        {
            return exception.ParamName ?? exception.Message;
        }
    }
}
