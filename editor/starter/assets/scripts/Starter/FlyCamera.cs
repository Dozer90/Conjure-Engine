using System.Numerics;
using Conjure;

namespace Game.Starter;

// Attach to a camera. Hold the right mouse button to look around and use WASD to fly.
public sealed class FlyCamera : ScriptBehaviour
{
    [Range(1, 30), Tooltip("Metres per second while flying.")]
    public float Speed = 6;

    [Range(0.001, 0.01), Tooltip("Radians per pixel of mouse movement.")]
    public float Sensitivity = 0.003f;

    protected override void OnUpdate(float deltaTime)
    {
        Transform camera = Transform;
        if (Input.IsMouseButtonDown(MouseButton.Right))
        {
            // Turn around the world's up axis and tilt around the camera's own right axis.
            Vector2 look = Input.MouseDelta * Sensitivity;
            Quaternion turn = Quaternion.CreateFromAxisAngle(Vector3.UnitY, -look.X);
            Quaternion tilt = Quaternion.CreateFromAxisAngle(Vector3.UnitX, -look.Y);
            camera.Rotation = Quaternion.Normalize(turn * camera.Rotation * tilt);
        }

        Vector3 direction = Vector3.Zero;
        if (Input.IsKeyDown(Key.W))
        {
            direction += camera.Forward;
        }
        if (Input.IsKeyDown(Key.S))
        {
            direction -= camera.Forward;
        }
        if (Input.IsKeyDown(Key.D))
        {
            direction += camera.Right;
        }
        if (Input.IsKeyDown(Key.A))
        {
            direction -= camera.Right;
        }

        // Normalising keeps diagonal flight at the same speed.
        if (direction.LengthSquared() > 0)
        {
            camera.Position += Vector3.Normalize(direction) * Speed * deltaTime;
        }
    }
}
