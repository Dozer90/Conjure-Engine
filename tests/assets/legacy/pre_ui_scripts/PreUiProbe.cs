using System.Numerics;
using Conjure;
using Conjure.Interop;

namespace Game;

/// <summary>
/// A script of a project made before Conjure.Ui existed: it holds a Color, draws through Diagnostics.Draw and catches
/// EntityNotAliveException. Each names a type that now lives in Conjure.Ui, so it compiles only once the project
/// references that assembly as well as Conjure.Managed.
/// </summary>
public sealed class PreUiProbe : ScriptBehaviour
{
    public Color Tint = Color.White;

    protected override void OnUpdate(float deltaTime)
    {
        try
        {
            Diagnostics.Draw.Line(Vector3.Zero, Transform.Forward, Tint);
        }
        catch (EntityNotAliveException exception)
        {
            Log.Warn("PreUiProbe: " + exception.Message);
        }
    }
}
