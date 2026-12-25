using System;
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// On DebugDrawer: draws a line, a box, a sphere and a label around its entity every update (diagnostics_draw_line,
/// diagnostics_draw_box, diagnostics_draw_sphere, diagnostics_draw_text). Drawing is a silent no-op without a
/// renderer and in Distribution, so a script cannot see the shapes: frame 5 checks that each draw is accepted, that
/// invalid arguments are refused with ArgumentException, and the RGBA8 packing every draw uses.
/// </summary>
public sealed class DebugDrawProbe : FeatureScript
{
    private const int ReportFrame = 5;
    private const float Size = 0.5f;

    private static readonly Color Red = new Color(1.0f, 0.0f, 0.0f, 1.0f);
    private static readonly Color Green = new Color(0.0f, 1.0f, 0.0f, 1.0f);
    private static readonly Color Blue = new Color(0.0f, 0.0f, 1.0f, 1.0f);
    private static readonly Color Mixed = new Color(0.0f, 0.5f, 1.0f, 0.25f);

    protected override void Tick(int frame, float deltaTime)
    {
        Vector3 centre = Transform.Position;
        Vector3 tip = centre + new Vector3(0.0f, 2.0f * Size, 0.0f);
        Vector3 halfExtents = new Vector3(Size, Size, Size);
        Vector3 label = centre + new Vector3(0.0f, 3.0f * Size, 0.0f);
        if (frame != ReportFrame)
        {
            Diagnostics.Draw.Line(centre, tip, Red);
            Diagnostics.Draw.Box(centre, halfExtents, Quaternion.Identity, Green);
            Diagnostics.Draw.Sphere(centre, Size, Blue);
            Diagnostics.Draw.Text(label, "feature_test", Color.White);
            return;
        }
        FeatureCheck.Run("DebugDrawProbe.line", () =>
        {
            Diagnostics.Draw.Line(centre, tip, Red);
            return null;
        });
        FeatureCheck.Run("DebugDrawProbe.box", () =>
        {
            Diagnostics.Draw.Box(centre, halfExtents, Quaternion.Identity, Green);
            return null;
        });
        FeatureCheck.Run("DebugDrawProbe.sphere", () =>
        {
            Diagnostics.Draw.Sphere(centre, Size, Blue);
            return null;
        });
        FeatureCheck.Run("DebugDrawProbe.text", () =>
        {
            Diagnostics.Draw.Text(label, "feature_test", Color.White, 1.0f);
            return null;
        });
        FeatureCheck.Run("DebugDrawProbe.invalid_arguments", () => FeatureCheck.All(
            FeatureCheck.Throws<ArgumentException>(
                "a negative sphere radius", () => Diagnostics.Draw.Sphere(centre, -1.0f, Blue)),
            FeatureCheck.Throws<ArgumentException>(
                "a NaN line lifetime", () => Diagnostics.Draw.Line(centre, tip, Red, float.NaN)),
            FeatureCheck.Throws<ArgumentException>(
                "an infinite box lifetime",
                () => Diagnostics.Draw.Box(centre, halfExtents, Quaternion.Identity, Green, float.PositiveInfinity)),
            FeatureCheck.Throws<ArgumentException>(
                "a NaN text lifetime", () => Diagnostics.Draw.Text(label, "x", Color.White, float.NaN))));
        FeatureCheck.Run("DebugDrawProbe.pack", () => FeatureCheck.All(
            FeatureCheck.Equal("Pack(red)", Diagnostics.Draw.Pack(Red), 0xFF0000FFu),
            FeatureCheck.Equal("Pack(0, 0.5, 1, 0.25)", Diagnostics.Draw.Pack(Mixed), 0x0080FF40u),
            FeatureCheck.Equal("Pack(transparent)", Diagnostics.Draw.Pack(Color.Transparent), 0u)));
    }
}
