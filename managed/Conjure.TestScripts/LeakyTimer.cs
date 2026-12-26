using System;
using Conjure;
using ThreadTimer = System.Threading.Timer;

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
    private static ThreadTimer? _timer;

    protected override void OnCreate()
    {
        if (!Arm)
        {
            return;
        }
        _timer = new ThreadTimer(_ => { }, this, 1000, 1000);
        // Only the timer queue should keep the assembly alive. Give the next variant a weak handle to it.
        AppContext.SetData(TimerKey, new WeakReference<ThreadTimer>(_timer));
        Armed = 1;
    }

    protected override void OnReload()
    {
        // The failed unload has been observed by now. Drain any callback before the case checks collection.
        if (AppContext.GetData(TimerKey) is WeakReference<ThreadTimer> previous
            && previous.TryGetTarget(out ThreadTimer? timer))
        {
            AppContext.SetData(TimerKey, null);
            timer.DisposeAsync().AsTask().GetAwaiter().GetResult();
            Armed = 0;
        }
    }
}
