using Conjure;

namespace Conjure.TestScripts;

/// <summary>
/// Attributes the inspector reads from the field metadata.
/// </summary>
public sealed class InspectorProbe : ScriptBehaviour
{
    [Range(0.0, 10.0)]
    [Category("Movement")]
    [Tooltip("Speed in metres per second")]
    public float Speed = 3.0f;

    [Category("")]
    public Mode Current = Mode.Run;

    [HideInInspector]
    public int Internal = 4;

    public int Updates;

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
    }
}

/// <summary>
/// A class in two files whose base is declared after it: the inspector lists a script's fields in the order of the
/// code, the base's first. No order here is the names'.
/// </summary>
public sealed partial class OrderedChild : OrderedBase
{
    public int Whisky;

    public float Mike;

    public string Alpha = "";
}

/// <summary>
/// The base of OrderedChild.
/// </summary>
public class OrderedBase : ScriptBehaviour
{
    public int Yankee;

    public int Bravo;
}
