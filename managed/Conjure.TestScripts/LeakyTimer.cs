using System;
using System.Threading;
using Conjure;

namespace Conjure.TestScripts;

/// <summary>
/// Keeps its load context alive on purpose when Arm is set: a static Timer rooted by the timer queue
/// references the instance and therefore the assembly (the documented .NET unload limitation).
/// </summary>
public sealed class LeakyTimer : ScriptBehaviour
{
    public bool Arm;
    public int Armed;

    private const string TimerKey = "Conjure.TestScripts.LeakyTimer";
    private static Timer? _timer;

    protected override void OnCreate()
    {
        if (!Arm)
        {
            return;
        }
        _timer = new Timer(_ => { }, this, 1000, 1000);
        // Only the timer queue should keep the assembly alive. Give the next variant a weak handle to it.
        AppContext.SetData(TimerKey, new WeakReference<Timer>(_timer));
        Armed = 1;
    }

    protected override void OnReload()
    {
        // The failed unload has been observed by now. Drain any callback before the case checks collection.
        if (AppContext.GetData(TimerKey) is WeakReference<Timer> previous && previous.TryGetTarget(out Timer? timer))
        {
            AppContext.SetData(TimerKey, null);
            timer.DisposeAsync().AsTask().GetAwaiter().GetResult();
            Armed = 0;
        }
    }
}
