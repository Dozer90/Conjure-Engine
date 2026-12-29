using System.Numerics;
using Conjure;
using MathF = System.MathF;

namespace Game.Starter;

// Attach to a coin or a pickup. The object spins about its own centre.
public sealed class SpinAndBob : ScriptBehaviour
{
    [Range(0, 360)]
    public float DegreesPerSecond = 90;

    [Range(0, 2), Tooltip("How far the object moves above and below its starting height.")]
    public float Height = 0.2f;

    [SerializeField, HideInInspector]
    private float _startY;

    protected override void OnStart()
    {
        _startY = Transform.Position.Y;
    }

    protected override void OnUpdate(float deltaTime)
    {
        Transform item = Transform;
        float angle = DegreesPerSecond * MathF.PI / 180 * deltaTime;
        item.Rotate(Quaternion.CreateFromAxisAngle(Vector3.UnitY, angle));

        // Measure from the starting height so the object never drifts away.
        Vector3 position = item.Position;
        position.Y = _startY + Height * MathF.Sin((float)Time.Seconds * 3);
        item.Position = position;
    }
}
