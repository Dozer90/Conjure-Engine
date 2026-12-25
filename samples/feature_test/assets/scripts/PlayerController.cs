using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On Player, a character controller standing on Ground: walks with WASD or gamepad 0's left stick, jumps with Space
/// or gamepad 0's A, falls under the world gravity, and plays its audio source (beep.ogg) on OnCollisionEnter. Frames
/// 155..170 walk along +X at WalkCheckSpeed whatever the input. Frame 1 checks the controller; frame 150 checks it
/// stands on walkable ground and casts a ray down to it; frame 170 checks the achieved velocity of the walk. The
/// checks wait until frame 150 because a jump in the first frames (the scene test presses gamepad A on frame 30) keeps
/// the player in the air for about 61 frames (JumpSpeed 5 m/s under 9.81 m/s^2).
/// </summary>
public sealed class PlayerController : FeatureScript
{
    private const int GroundReportFrame = 150;
    private const int WalkStartFrame = 155;
    private const int WalkReportFrame = 170;
    private const float WalkCheckSpeed = 2.0f;
    private const float RayLift = 0.5f;

    public float MoveSpeed = 4.0f;
    public float JumpSpeed = 5.0f;

    [SerializeField]
    [HideInInspector]
    private float _verticalSpeed;

    [SerializeField]
    [HideInInspector]
    private int _collisionsHeard;

    /// <summary>
    /// The OnCollisionEnter calls so far, each of which played the beep.
    /// </summary>
    public int CollisionsHeard => _collisionsHeard;

    protected override void Tick(int frame, float deltaTime)
    {
        Entity self = Entity;
        CharacterController controller = self.CharacterController;
        if (frame == 1)
        {
            FeatureCheck.Run("PlayerController.controller", () => FeatureCheck.All(
                FeatureCheck.That(controller.Exists, "Player has no character controller"),
                FeatureCheck.AtLeast("radius", controller.Data.Radius, 0.01f)));
        }
        if (frame == GroundReportFrame)
        {
            bool grounded = controller.IsGrounded;
            FeatureCheck.Run("PlayerController.grounded", () => FeatureCheck.Equal("IsGrounded", grounded, true));
            Vector3 feet = self.Transform.World.Position;
            FeatureCheck.Run("PlayerController.ground_raycast", () =>
            {
                bool hit = Physics.Raycast(feet + Vector3.UnitY * RayLift, -Vector3.UnitY, 3.0f, out RaycastHit found,
                    ignore: self);
                return FeatureCheck.All(
                    FeatureCheck.Equal("ray hit the ground", hit, true),
                    FeatureCheck.AtLeast("ground normal y", found.Normal.Y, 0.7f),
                    FeatureCheck.Near("distance to the ground", found.Distance, RayLift, 0.15f));
            });
        }
        if (frame == WalkReportFrame)
        {
            Vector3 velocity = controller.Velocity;
            FeatureCheck.Run("PlayerController.velocity", () =>
                FeatureCheck.Near("velocity x of the walk", velocity.X, WalkCheckSpeed, 0.3f));
        }
        controller.Move(DesiredVelocity(frame, controller.IsGrounded, deltaTime));
    }

    protected override void OnCollisionEnter(in Collision collision)
    {
        ++_collisionsHeard;
        AudioSource source = Entity.AudioSource;
        if (source.Exists)
        {
            source.Play();
        }
    }

    /// <summary>
    /// The velocity the next fixed step tries to reach: the input (or the scripted walk) horizontally, gravity and
    /// jumps vertically.
    /// </summary>
    private Vector3 DesiredVelocity(int frame, bool grounded, float deltaTime)
    {
        Vector3 horizontal = Vector3.Zero;
        if (frame >= WalkStartFrame && frame <= WalkReportFrame)
        {
            horizontal = new Vector3(WalkCheckSpeed, 0.0f, 0.0f);
        }
        else
        {
            Vector2 stick = new Vector2(
                Input.GamepadAxis(0, GamepadAxis.LeftX), Input.GamepadAxis(0, GamepadAxis.LeftY));
            stick.X += (Input.IsKeyDown(Key.D) ? 1.0f : 0.0f) - (Input.IsKeyDown(Key.A) ? 1.0f : 0.0f);
            stick.Y += (Input.IsKeyDown(Key.S) ? 1.0f : 0.0f) - (Input.IsKeyDown(Key.W) ? 1.0f : 0.0f);
            if (stick.LengthSquared() > 1.0f)
            {
                stick = Vector2.Normalize(stick);
            }
            horizontal = new Vector3(stick.X, 0.0f, stick.Y) * MoveSpeed;
        }
        bool jump = Input.IsKeyPressed(Key.Space) || Input.IsGamepadButtonPressed(0, GamepadButton.A);
        if (grounded && jump)
        {
            _verticalSpeed = JumpSpeed;
        }
        else if (grounded && _verticalSpeed <= 0.0f)
        {
            _verticalSpeed = -1.0f;
        }
        else
        {
            _verticalSpeed += Physics.Gravity.Y * deltaTime;
        }
        return horizontal + new Vector3(0.0f, _verticalSpeed, 0.0f);
    }
}
