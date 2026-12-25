using System;
using Conjure;
using Conjure.Interop;

namespace Game;

/// <summary>
/// On TimeProbe: the frame clock of the frame block and the frame statistics. Frame 1 remembers the frame index, the
/// clocks and the fixed step index; frame 2 checks the update's delta against Time.DeltaTime, the fixed delta, the time
/// scale (1: nothing in the sample changes it) and the current phase. Over frames 2 to 61 it adds up the update deltas;
/// frame 61 checks that the frame index advanced by exactly 60, that both clocks advanced by that sum and that fixed
/// steps ran, and reads the latest frame sample (diagnostics_frame_stats): a positive frame time and finite phase
/// times of at least 0.
/// </summary>
public sealed class TimeProbe : FeatureScript
{
    private const int FirstFrame = 1;
    private const int ClockFrame = 2;
    private const int SpanFrames = 60;
    private const double ClockTolerance = 0.01;

    [SerializeField]
    [HideInInspector]
    private long _firstFrameIndex;

    [SerializeField]
    [HideInInspector]
    private double _firstSeconds;

    [SerializeField]
    [HideInInspector]
    private double _firstUnscaledSeconds;

    [SerializeField]
    [HideInInspector]
    private long _firstFixedStep;

    [SerializeField]
    [HideInInspector]
    private double _deltaSum;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame == FirstFrame)
        {
            _firstFrameIndex = (long)Time.FrameIndex;
            _firstSeconds = Time.Seconds;
            _firstUnscaledSeconds = Time.UnscaledSeconds;
            _firstFixedStep = Time.FixedStepIndex;
            return;
        }
        if (frame > FirstFrame + SpanFrames)
        {
            return;
        }
        _deltaSum += deltaTime;
        if (frame == ClockFrame)
        {
            ReportClock(deltaTime);
        }
        if (frame == FirstFrame + SpanFrames)
        {
            ReportSpan();
        }
    }

    private static void ReportClock(float deltaTime)
    {
        FeatureCheck.Run("TimeProbe.delta_time", () => FeatureCheck.All(
            FeatureCheck.Equal("Time.DeltaTime", Time.DeltaTime, deltaTime),
            FeatureCheck.That(deltaTime > 0.0f, "the update delta is " + FeatureCheck.Text(deltaTime))));
        FeatureCheck.Run("TimeProbe.fixed_delta_time", () => FeatureCheck.That(
            Time.FixedDeltaTime > 0.0f && float.IsFinite(Time.FixedDeltaTime),
            "Time.FixedDeltaTime: actual " + FeatureCheck.Text(Time.FixedDeltaTime) + ", expected a positive value"));
        FeatureCheck.Run("TimeProbe.time_scale", () => FeatureCheck.Equal("Time.TimeScale", Time.TimeScale, 1.0f));
        FeatureCheck.Run("TimeProbe.phase", () =>
            FeatureCheck.Equal("Time.CurrentPhase", Time.CurrentPhase, ScriptPhase.Update));
    }

    private void ReportSpan()
    {
        long frames = (long)Time.FrameIndex - _firstFrameIndex;
        double seconds = Time.Seconds - _firstSeconds;
        double unscaled = Time.UnscaledSeconds - _firstUnscaledSeconds;
        long fixedSteps = Time.FixedStepIndex - _firstFixedStep;
        double deltaSum = _deltaSum;
        FeatureCheck.Run("TimeProbe.frame_index_advances", () =>
            FeatureCheck.Equal("frames over " + SpanFrames + " updates", frames, (long)SpanFrames));
        FeatureCheck.Run("TimeProbe.seconds_advance", () => FeatureCheck.All(
            NearSeconds("Time.Seconds advance", seconds, deltaSum),
            NearSeconds("Time.UnscaledSeconds advance", unscaled, deltaSum)));
        FeatureCheck.Run("TimeProbe.fixed_steps", () => FeatureCheck.That(
            fixedSteps > 0,
            "fixed steps over " + SpanFrames + " updates: actual " + fixedSteps + ", expected more than 0"));
        FeatureCheck.Run("TimeProbe.frame_stats", () =>
        {
            FrameStats stats = Diagnostics.Stats;
            string? badPhase = null;
            for (int phase = 0; phase < FrameStats.PhaseCount && badPhase == null; ++phase)
            {
                float milliseconds = stats.PhaseMs(phase);
                if (!(milliseconds >= 0.0f) || !float.IsFinite(milliseconds))
                {
                    badPhase = "phase " + (EnginePhase)phase + ": actual " + FeatureCheck.Text(milliseconds)
                        + " ms, expected a finite value of at least 0";
                }
            }
            return FeatureCheck.All(
                FeatureCheck.That(
                    stats.FrameMs > 0.0f && float.IsFinite(stats.FrameMs),
                    "frame time: actual " + FeatureCheck.Text(stats.FrameMs) + " ms, expected a positive value"),
                badPhase);
        });
    }

    private static string? NearSeconds(string what, double actual, double expected)
    {
        if (Math.Abs(actual - expected) <= ClockTolerance)
        {
            return null;
        }
        return what + ": actual " + FeatureCheck.Text(actual) + " s, expected " + FeatureCheck.Text(expected)
            + " s within " + FeatureCheck.Text(ClockTolerance);
    }
}
