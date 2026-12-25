using Conjure;

namespace Game;

/// <summary>
/// On DisabledEntity, which is disabled in the scene: the script of a disabled entity never updates, so this script
/// reports the failed check 'MustNotRun.updated' the first time any update callback runs, and nothing otherwise.
/// FeatureChecklist checks from outside that it stayed idle. It derives from ScriptBehaviour, not FeatureScript, so
/// that no update of its own counts anything.
/// </summary>
public sealed class MustNotRun : ScriptBehaviour
{
    [SerializeField]
    [HideInInspector]
    private bool _reported;

    /// <summary>
    /// The number of update callbacks that ran (0 while the entity stays disabled).
    /// </summary>
    public int Updates { get; private set; }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        Ran("OnFixedUpdate");
    }

    protected override void OnUpdate(float deltaTime)
    {
        Ran("OnUpdate");
    }

    protected override void OnLateUpdate(float deltaTime)
    {
        Ran("OnLateUpdate");
    }

    private void Ran(string callback)
    {
        ++Updates;
        if (_reported)
        {
            return;
        }
        _reported = true;
        FeatureCheck.Fail("MustNotRun.updated", callback + " ran on " + Entity.Name + ", which is disabled");
    }
}
