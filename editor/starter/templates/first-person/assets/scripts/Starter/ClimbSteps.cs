using System.Numerics;
using Conjure;

namespace Game.Starter;

// Walk with WASD, look with the mouse, and jump with Space. Reach the glowing block. R restarts.
public sealed class ClimbSteps : ScriptBehaviour
{
    [Range(1, 10)]
    public float Speed = 4;

    [Range(1, 10), Tooltip("Upward speed when you press Space.")]
    public float JumpSpeed = 5;

    private Entity _camera;
    private Entity _goal;
    [SerializeField, HideInInspector]
    private float _yaw;

    [SerializeField, HideInInspector]
    private float _pitch;
    private bool _jump;

    protected override void OnReload()
    {
        if (IsActive)
        {
            OnEnable();
        }
    }

    protected override void OnEnable()
    {
        _camera = Conjure.Entity.Find("Camera");
        _goal = Conjure.Entity.Find("Goal");
        Input.CursorMode = CursorMode.Disabled;
    }

    protected override void OnDisable()
    {
        Input.CursorMode = CursorMode.Normal;
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (Input.IsKeyPressed(Key.R))
        {
            Scene.Load("assets://scenes/main.scene.json");
            return;
        }

        // Limit the tilt so looking up or down never flips the view.
        Vector2 look = Input.MouseDelta * 0.003f;
        _yaw -= look.X;
        _pitch = System.Math.Clamp(_pitch - look.Y, -1.5f, 1.5f);
        _jump |= Input.IsKeyPressed(Key.Space);
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        // Walk in the direction we face, even when looking up.
        Vector3 walk = Vector3.Zero;
        if (Input.IsKeyDown(Key.W))
        {
            walk.Z--;
        }
        if (Input.IsKeyDown(Key.S))
        {
            walk.Z++;
        }
        if (Input.IsKeyDown(Key.A))
        {
            walk.X--;
        }
        if (Input.IsKeyDown(Key.D))
        {
            walk.X++;
        }
        if (walk != Vector3.Zero)
        {
            walk = Vector3.Normalize(walk) * Speed;
        }

        // Keep falling between steps. The controller handles gravity and collisions.
        CharacterController body = Entity.CharacterController;
        walk.Y = _jump && body.IsGrounded ? JumpSpeed : body.Velocity.Y;
        _jump = false;
        body.Move(Vector3.Transform(walk, Quaternion.CreateFromAxisAngle(Vector3.UnitY, _yaw)));
    }

    protected override void OnLateUpdate(float deltaTime)
    {
        // The player's position is at their feet.
        Vector3 feet = Transform.Position;
        if (_camera.IsAlive)
        {
            Transform view = _camera.Transform;
            view.Position = feet + Vector3.UnitY * 1.6f;
            view.Rotation = Quaternion.CreateFromYawPitchRoll(_yaw, _pitch, 0);
        }
        if (_goal.IsAlive && Vector3.Distance(feet, _goal.Transform.Position) < 1.2f)
        {
            _goal.Destroy();
        }
    }
}
