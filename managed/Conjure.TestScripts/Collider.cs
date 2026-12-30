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

/// <summary>
/// Saves readings on both clocks so the test can deliver contacts out of step with the frame.
/// </summary>
public sealed class ContactClockProbe : ScriptBehaviour
{
    public double First;
    public double Second;
    public double Third;
    public double FirstFrame;
    public double SecondFrame;
    public double Overlap;
    public double Left;
    public double Hit;
    public double Touching;
    public double Separated;
    public double Fixed;
    public double Update;
    private int _count;

    protected override void OnTriggerEnter(Entity other)
    {
        switch (++_count)
        {
            case 1:
                First = Time.PhysicsSeconds;
                FirstFrame = Time.Seconds;
                break;
            case 2:
                Second = Time.PhysicsSeconds;
                SecondFrame = Time.Seconds;
                break;
            case 3:
                Third = Time.PhysicsSeconds;
                break;
        }
    }

    protected override void OnTriggerStay(Entity other) => Overlap = Time.PhysicsSeconds;
    protected override void OnTriggerExit(Entity other) => Left = Time.PhysicsSeconds;
    protected override void OnCollisionEnter(in Collision collision) => Hit = Time.PhysicsSeconds;
    protected override void OnCollisionStay(in Collision collision) => Touching = Time.PhysicsSeconds;

    protected override void OnCollisionExit(in Collision collision)
    {
        Separated = Time.PhysicsSeconds;
        throw new System.InvalidOperationException("Contact clock probe exit");
    }

    protected override void OnFixedUpdate(float fixedDeltaTime) => Fixed = Time.PhysicsSeconds;
    protected override void OnUpdate(float deltaTime) => Update = Time.PhysicsSeconds;
}
