using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On MainCamera: orbits Target at the radius and height the camera starts at, turning by Speed per second plus the
/// player's input (the mouse while the right button is held, gamepad 0's right stick, Q and E), and looks at Target
/// every update. It reaches the camera_* entries and the transform's local, world and world-matrix entries. Its checks
/// are reported on frame 3, after two frames placed and propagated the camera.
/// </summary>
public sealed class CameraOrbit : FeatureScript
{
    private const int ReportFrame = 3;
    private const float ExpectedFovRadians = MathF.PI / 3.0f;
    private const float PickDepth = 5.0f;

    public Vector3 Target = new Vector3(0.0f, 1.0f, 0.0f);
    public float Speed = 0.15f;
    public float MouseSensitivity = 0.005f;
    public float StickSpeed = 1.5f;

    private bool _initialised;
    private float _yaw;
    private float _radius;
    private float _height;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame == ReportFrame)
        {
            ReportPoseChecks();
        }
        Orbit(deltaTime);
        if (frame == ReportFrame)
        {
            ReportCameraChecks();
        }
    }

    /// <summary>
    /// Moves the camera along its orbit and aims it at Target (transform_set_local, then LookAt through
    /// transform_get_world and transform_set_world).
    /// </summary>
    private void Orbit(float deltaTime)
    {
        Transform transform = Transform;
        if (!_initialised)
        {
            Vector3 start = transform.Position - Target;
            _yaw = MathF.Atan2(start.X, start.Z);
            _radius = MathF.Max(1.0f, MathF.Sqrt(start.X * start.X + start.Z * start.Z));
            _height = start.Y;
            _initialised = true;
        }
        float turn = Speed * deltaTime;
        if (Input.IsMouseButtonDown(MouseButton.Right))
        {
            turn += Input.MouseDelta.X * MouseSensitivity;
        }
        turn += Input.GamepadAxis(0, GamepadAxis.RightX) * StickSpeed * deltaTime;
        if (Input.IsKeyDown(Key.Q))
        {
            turn -= StickSpeed * deltaTime;
        }
        if (Input.IsKeyDown(Key.E))
        {
            turn += StickSpeed * deltaTime;
        }
        _yaw += turn;
        TransformData local = transform.Local;
        local.Position = Target + new Vector3(MathF.Sin(_yaw) * _radius, _height, MathF.Cos(_yaw) * _radius);
        transform.Local = local;
        transform.LookAt(Target);
    }

    /// <summary>
    /// The checks on the pose entries, made before this update moves the camera.
    /// </summary>
    private void ReportPoseChecks()
    {
        Transform transform = Transform;
        // The camera is a root, so its propagated world matrix holds the local position written last update.
        FeatureCheck.Run("CameraOrbit.world_matrix", () =>
            FeatureCheck.Near("translation", transform.WorldMatrix.Translation, transform.Position, 1e-3f));
        FeatureCheck.Run("CameraOrbit.local_round_trip", () =>
        {
            TransformData written = new TransformData
            {
                Position = new Vector3(1.0f, 2.0f, 3.0f),
                Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitY, 0.5f),
                Scale = Vector3.One,
            };
            transform.Local = written;
            TransformData read = transform.Local;
            return FeatureCheck.All(
                FeatureCheck.Near("position", read.Position, written.Position, 1e-5f),
                FeatureCheck.Near(
                    "rotation angle", FeatureCheck.AngleBetween(read.Rotation, written.Rotation), 0.0f, 2e-3f));
        });
        FeatureCheck.Run("CameraOrbit.world_round_trip", () =>
        {
            TransformData written = new TransformData
            {
                Position = new Vector3(-2.0f, 4.0f, 6.0f),
                Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitX, -0.25f),
                Scale = Vector3.One,
            };
            transform.World = written;
            TransformData world = transform.World;
            TransformData local = transform.Local;
            return FeatureCheck.All(
                FeatureCheck.Near("world position", world.Position, written.Position, 1e-4f),
                FeatureCheck.Near("local position of a root", local.Position, written.Position, 1e-4f),
                FeatureCheck.Near(
                    "rotation angle", FeatureCheck.AngleBetween(world.Rotation, written.Rotation), 0.0f, 2e-3f));
        });
    }

    /// <summary>
    /// The checks on the camera entries, made after this update placed and aimed the camera.
    /// </summary>
    private void ReportCameraChecks()
    {
        Entity self = Entity;
        Transform transform = Transform;
        FeatureCheck.Run("CameraOrbit.main_camera", () =>
        {
            Camera main = Camera.Main;
            return FeatureCheck.All(
                FeatureCheck.That(main.Exists, "Camera.Main does not exist"),
                FeatureCheck.Equal("Camera.Main entity", main.Entity, self));
        });
        FeatureCheck.Run("CameraOrbit.settings", () =>
        {
            CameraData data = new Camera(self).Settings.CameraData;
            return FeatureCheck.All(
                FeatureCheck.Equal("projection", data.Projection, ProjectionType.Perspective),
                FeatureCheck.Near("vertical field of view", data.VerticalFovRadians, ExpectedFovRadians, 1e-3f));
        });
        FeatureCheck.Run("CameraOrbit.look_at", () =>
        {
            Vector3 expected = Vector3.Normalize(Target - transform.Position);
            return FeatureCheck.Near("forward", transform.Forward, expected, 1e-3f);
        });
        bool hasArea = Screen.Width > 0 && Screen.Height > 0;
        Vector2 centre = Screen.Size * 0.5f;
        FeatureCheck.Run("CameraOrbit.screen_ray", () =>
        {
            bool inside = new Camera(self).ScreenPointToRay(centre, out Ray ray);
            bool drawn = new Camera(self).ScreenPointToDrawnRay(centre, out Ray drawnRay);
            return FeatureCheck.All(
                FeatureCheck.Equal("drawn ray for a screen with area", drawn, hasArea),
                FeatureCheck.Near("drawn direction through the centre", drawnRay.Direction, transform.Forward, 2e-3f),
                FeatureCheck.Equal("returned true for a screen with area", inside, hasArea),
                FeatureCheck.Near("direction through the centre", ray.Direction, transform.Forward, 2e-3f));
        });
        Vector3 ahead = transform.Position + transform.Forward * PickDepth;
        FeatureCheck.Run("CameraOrbit.world_to_screen", () =>
        {
            bool visible = new Camera(self).WorldToScreen(ahead, out Vector3 pixelAndDepth);
            if (!hasArea)
            {
                return FeatureCheck.Equal("visible on a screen without area", visible, false);
            }
            return FeatureCheck.All(
                FeatureCheck.Equal("visible", visible, true),
                FeatureCheck.Near("depth", pixelAndDepth.Z, PickDepth, 1e-2f),
                FeatureCheck.Near("pixel x", pixelAndDepth.X, centre.X, 1.0f),
                FeatureCheck.Near("pixel y", pixelAndDepth.Y, centre.Y, 1.0f));
        });
        FeatureCheck.Run("CameraOrbit.screen_to_world", () =>
        {
            if (!hasArea)
            {
                return FeatureCheck.Throws<InvalidOperationException>(
                    "ScreenToWorld on a screen without area", () => new Camera(self).ScreenToWorld(centre, PickDepth));
            }
            return FeatureCheck.Near("point", new Camera(self).ScreenToWorld(centre, PickDepth), ahead, 1e-2f);
        });
        FeatureCheck.Run("CameraOrbit.cursor_mode", () =>
        {
            CursorMode mode = Input.CursorMode;
            Input.CursorMode = mode;
            return FeatureCheck.Equal("cursor mode after writing it back", Input.CursorMode, mode);
        });
    }
}
