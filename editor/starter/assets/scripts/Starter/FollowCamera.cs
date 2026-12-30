using System.Numerics;
using Conjure;

namespace Game.Starter;

// Attach to a camera at the root of the scene.
public sealed class FollowCamera : ScriptBehaviour
{
    [Tooltip("Drag the object to follow here.")]
    public Entity Target;

    public Vector3 Offset = new Vector3(0, 3, 6);

    protected override void OnLateUpdate(float deltaTime)
    {
        // Wait until the target has moved. It may have left the scene.
        if (!Target.IsAlive)
        {
            return;
        }

        Vector3 centre = Target.Transform.Interpolated.Position;
        Transform camera = Transform;
        camera.Position = centre + Offset;

        // Looking straight down needs a different up direction.
        if (Offset != Vector3.Zero)
        {
            camera.LookAt(centre, Offset.X == 0 && Offset.Z == 0 ? Vector3.UnitZ : Vector3.UnitY);
        }
    }
}
