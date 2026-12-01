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
