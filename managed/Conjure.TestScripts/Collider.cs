using Conjure;

namespace Conjure.TestScripts;

/// <summary>
/// Records collision and trigger callbacks; OnCollisionStay counts in Stays and keeps its last impulse in
/// LastStayImpulse.
/// </summary>
public sealed class Collider : ScriptBehaviour
{
    public int Enters;
    public int Exits;
    public int Stays;
    public int TriggerEnters;
    public int TriggerStays;
    public int TriggerExits;
    public Entity LastOther;
    public float LastImpulse;
    public float LastStayImpulse;
    public float LastNormalX;

    protected override void OnCollisionEnter(in Collision collision)
    {
        ++Enters;
        LastOther = collision.Other;
        LastImpulse = collision.Impulse;
        LastNormalX = collision.Normal.X;
    }

    protected override void OnCollisionExit(in Collision collision)
    {
        ++Exits;
        LastOther = collision.Other;
    }

    protected override void OnCollisionStay(in Collision collision)
    {
        ++Stays;
        LastOther = collision.Other;
        LastStayImpulse = collision.Impulse;
    }

    protected override void OnTriggerEnter(Entity other)
    {
        ++TriggerEnters;
        LastOther = other;
    }

    protected override void OnTriggerStay(Entity other)
    {
        ++TriggerStays;
        LastOther = other;
    }

    protected override void OnTriggerExit(Entity other)
    {
        ++TriggerExits;
        LastOther = other;
    }
}

/// <summary>
/// Overrides only the enter callback: exit records must not reach it.
/// </summary>
public sealed class EnterOnlyCollider : ScriptBehaviour
{
    public int Enters;

    protected override void OnCollisionEnter(in Collision collision)
    {
        ++Enters;
    }
}
