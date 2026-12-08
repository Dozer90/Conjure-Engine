using System;
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// On Helmet: spins the entity about the world Y axis by DegreesPerSecond through Transform.Rotate. Frame 60 checks
/// that the rotation advanced by the sum of the steps applied and that spinning left the position alone.
/// </summary>
public sealed class Spinner : FeatureScript
{
    private const int ReportFrame = 60;

    public float DegreesPerSecond = 45.0f;

    [SerializeField]
    [HideInInspector]
    private Quaternion _startRotation = Quaternion.Identity;

    [SerializeField]
    [HideInInspector]
    private Vector3 _startPosition;

    [SerializeField]
    [HideInInspector]
    private float _spunRadians;

    protected override void Tick(int frame, float deltaTime)
    {
        Transform transform = Transform;
        if (frame == 1)
        {
            _startRotation = transform.Rotation;
            _startPosition = transform.Position;
        }
        if (frame == ReportFrame)
        {
            Quaternion rotation = transform.Rotation;
            Vector3 position = transform.Position;
            float spun = _spunRadians;
            FeatureCheck.Run("Spinner.rotation_advances", () => FeatureCheck.Near(
                "angle spun", FeatureCheck.AngleBetween(_startRotation, rotation), SpunAngle(spun), 2e-3f));
            FeatureCheck.Run("Spinner.position_kept", () =>
                FeatureCheck.Near("position", position, _startPosition, 1e-5f));
        }
        float step = DegreesPerSecond * MathF.PI / 180.0f * deltaTime;
        transform.Rotate(Quaternion.CreateFromAxisAngle(Vector3.UnitY, step));
        _spunRadians += step;
    }

    /// <summary>
    /// The angle between two rotations 'radians' apart about one axis, which AngleBetween measures in [0, pi].
    /// </summary>
    private static float SpunAngle(float radians)
    {
        float wrapped = radians % (2.0f * MathF.PI);
        return wrapped > MathF.PI ? 2.0f * MathF.PI - wrapped : wrapped;
    }
}
