using System;
using Conjure;

namespace Game;

/// <summary>
/// The base of the feature_test scripts that report checks. It counts the script's own updates (the first OnUpdate is
/// frame 1) in a serialised field, so a hot reload or a play-mode snapshot restore keeps the count and no check is
/// reported twice, and calls Tick with that frame. Every check of a script is reported at a fixed frame of this count.
/// A derived script keeps every value a later update reads (progress flags, the entities it made) in serialised fields
/// for the same reason; a value it does not serialise is one it can derive again after a reload (CameraOrbit's orbit).
/// An exception Tick lets escape is reported once as the failed check '&lt;Script&gt;.unexpected_exception' instead of
/// reaching the script guard, which would log an ERROR and, after three in a row, stop the script.
/// </summary>
public abstract class FeatureScript : ScriptBehaviour
{
    [SerializeField]
    [HideInInspector]
    private int _frame;

    [SerializeField]
    [HideInInspector]
    private bool _exceptionReported;

    /// <summary>
    /// The number of updates this script has run, the current one included.
    /// </summary>
    public int Frame => _frame;

    /// <summary>
    /// Counts the update and runs Tick.
    /// </summary>
    protected sealed override void OnUpdate(float deltaTime)
    {
        ++_frame;
        try
        {
            Tick(_frame, deltaTime);
        }
        catch (Exception exception)
        {
            if (_exceptionReported)
            {
                return;
            }
            _exceptionReported = true;
            FeatureCheck.Fail(
                GetType().Name + ".unexpected_exception",
                "frame " + _frame + ": " + exception.GetType().Name + ": " + exception.Message);
        }
    }

    /// <summary>
    /// The script's update: 'frame' is Frame, 1 on the first update.
    /// </summary>
    protected abstract void Tick(int frame, float deltaTime);
}
