using System;
using System.Numerics;
using Conjure;

namespace Conjure.TestScripts;

/// <summary>Checks public game-wide random calls from the same script assembly as a game.</summary>
public sealed class RngProbe : ScriptBehaviour
{
    public long Before;
    public long First;
    public long Reloaded;
    public string Errors = "";
    public int Samples;
    public int Picked;
    public int RejectedShortRemainder;
    public string Shuffled = "";

    private static long Pair() => ((long)(Rng.Value * 16777216) << 24) | (long)(Rng.Value * 16777216);

    protected override void OnCreate()
    {
        Before = Pair();
        int[] items = [1, 2, 3, 4];
        Rng.Seed(42);
        Picked = Rng.Pick(items);
        RejectedShortRemainder = Rng.Range(int.MinValue, 1);
        Rng.Seed(42);
        Rng.Shuffle(items);
        Shuffled = string.Join(",", items);
        Errors = ProbeSupport.Catch(() => Rng.Range(4, 4)) + ","
            + ProbeSupport.Catch(() => Rng.Range(float.NaN, 2f)) + ","
            + ProbeSupport.Catch(() => Rng.Pick(Array.Empty<int>()));
        for (int i = 0; i < 256; ++i)
        {
            float value = Rng.Value;
            int face = Rng.Range(1, 7);
            int wide = Rng.Range(int.MinValue, int.MaxValue);
            float distance = Rng.Range(-1f, 1f);
            float close = Rng.Range(1f, MathF.BitIncrement(1f));
            float large = Rng.Range(float.MinValue, float.MaxValue);
            Vector2 disk = Rng.InsideCircle;
            Vector3 ball = Rng.InsideSphere;
            Vector3 forward = Rng.Direction;
            if (value >= 0 && value < 1 && face >= 1 && face <= 6 && wide < int.MaxValue
                && distance >= -1f && distance < 1f && close == 1f && float.IsFinite(large)
                && disk.LengthSquared() <= 1f && ball.LengthSquared() <= 1f
                && MathF.Abs(forward.Length() - 1f) < 0.00001f && Rng.Chance(1f) && !Rng.Chance(0f))
            {
                ++Samples;
            }
        }
        Rng.Seed(42);
        First = Pair();
    }

    protected override void OnReload()
    {
        Reloaded = Pair();
    }
}

/// <summary>Records callback order, the two clocks and the lifetime of a timer handle.</summary>
public sealed class TimerProbe : ScriptBehaviour
{
    public string Trace = "";
    public string Errors = "";
    public int Repeats;
    public int Real;
    public int Running;
    public int Throws;
    public int Updates;
    public bool Fault;
    private Timer _repeat;
    private Timer _later;

    protected override void OnCreate()
    {
        Errors = ProbeSupport.Catch(() => After(-1, () => { })) + ","
            + ProbeSupport.Catch(() => Every(0, () => { })) + ","
            + ProbeSupport.Catch(() => After(float.NaN, () => { })) + ","
            + ProbeSupport.Catch(() => Every(1, null!));
        if (Fault)
        {
            _repeat = Every(0.25f, () =>
            {
                ++Throws;
                throw new InvalidOperationException("timer fault");
            });
            return;
        }
        After(0, () =>
        {
            Trace += "A";
            _later.Stop();
            _later.Stop();
            After(0, () => Trace += "B");
        });
        _later = After(0, () => Trace += "cancelled");
        _repeat = Every(0.5f, () =>
        {
            if (++Repeats == 2)
            {
                _repeat.Stop();
            }
        });
        Every(0.5f, () => ++Real, unscaled: true);
    }

    protected override void OnStart()
    {
        Trace += "S";
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        Trace += "U";
        Running = _repeat.IsRunning ? 1 : 0;
    }

    protected override void OnReload()
    {
        After(0, () => Trace += "R");
    }
}

/// <summary>A timer has an owner even without a per-frame method.</summary>
public sealed class DelayedProbe : ScriptBehaviour
{
    public int Calls;

    protected override void OnCreate()
    {
        After(0.5f, () => ++Calls);
    }
}
