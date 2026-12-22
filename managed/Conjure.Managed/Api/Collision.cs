using System.Numerics;

namespace Conjure;

/// <summary>
/// One contact as delivered to OnCollisionEnter / OnCollisionExit: the other entity, the contact point,
/// the normal pointing away from this entity and the impulse.
/// </summary>
public readonly struct Collision
{
    public Collision(Entity other, Vector3 point, Vector3 normal, float impulse)
    {
        Other = other;
        Point = point;
        Normal = normal;
        Impulse = impulse;
    }

    public Entity Other { get; }

    public Vector3 Point { get; }

    public Vector3 Normal { get; }

    /// <summary>
    /// The impulse of the hit on OnCollisionEnter, while the project estimates contact impulses (it does unless
    /// estimate_contact_impulses is off); 0 on OnCollisionStay and OnCollisionExit. An enter reported late has 0, or
    /// only the impulse of another part of the body that touched in the step that reports it.
    /// </summary>
    public float Impulse { get; }
}
