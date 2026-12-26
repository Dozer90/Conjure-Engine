using System;
using System.Collections.Generic;
using Conjure;
using Conjure.Interop;

namespace Game;

/// <summary>
/// On ChecklistReporter: the diagnostics the other scripts do not reach, and the end of the run. Frame 1 provokes a
/// caught EntityNotAliveException (a dead entity's local transform) and reads it back as the last native error
/// (diagnostics_last_error). Frame 2 reads the call counter of diagnostics_check, which frame 1's checks raised
/// (diagnostics_call_count; a Distribution build keeps no counters and records an informational check instead).
/// Frame 3 sets Time.TimeScale to the scale it already has (time_set_scale; the run keeps its speed) and reads its own
/// write, and checks that a negative scale is refused with ArgumentOutOfRangeException. Frame 10 checks from outside
/// that MustNotRun on DisabledEntity never ran. Frame 600 reports the informational 'feature_test.complete' and
/// 'feature_test.call_counts', whose detail names every native entry not called so far ("" when all were). Neither
/// fails: the coverage gate that reads the counters lives in the test, not here.
/// </summary>
public sealed class FeatureChecklist : FeatureScript
{
    /// <summary>
    /// The update on which the run is complete.
    /// </summary>
    public const int CompleteFrame = 600;

    private const string DisabledName = "DisabledEntity";
    private const int LastErrorFrame = 1;
    private const int CallCountFrame = 2;
    private const int TimeScaleFrame = 3;
    private const int IdleFrame = 10;

    protected override void Tick(int frame, float deltaTime)
    {
        switch (frame)
        {
            case LastErrorFrame:
                ReportLastError();
                break;
            case CallCountFrame:
                ReportCallCount();
                break;
            case TimeScaleFrame:
                ReportTimeScale();
                FeatureCheck.Run("FeatureChecklist.save", () => FeatureCheck.Equal(
                    "absent text file", Save.ReadText("missing-feature-probe.txt", "fallback"), "fallback"));
                FeatureCheck.Run("FeatureChecklist.window", () =>
                {
                    var size = GameWindow.Size;
                    string title = GameWindow.Title;
                    bool fullscreen = GameWindow.IsFullscreen;
                    GameWindow.Size = size;
                    GameWindow.Title = title;
                    GameWindow.IsFullscreen = fullscreen;
                    return FeatureCheck.All(
                        FeatureCheck.Equal("logical window size", GameWindow.Size, size),
                        FeatureCheck.Equal("window title", GameWindow.Title, title),
                        FeatureCheck.Equal("fullscreen", GameWindow.IsFullscreen, fullscreen));
                });
                break;
            case IdleFrame:
                ReportMustNotRunIdle();
                break;
            case CompleteFrame:
                FeatureCheck.Info("feature_test.complete", "frame " + CompleteFrame);
                FeatureCheck.Info("feature_test.call_counts", UncalledEntries());
                break;
        }
    }

    private static void ReportLastError()
    {
        FeatureCheck.Run("FeatureChecklist.last_error", () =>
        {
            Entity dead = Entity.Create();
            dead.Destroy();
            string? thrown = FeatureCheck.Throws<EntityNotAliveException>(
                "Transform.Local of a destroyed entity", () => _ = dead.Transform.Local);
            string message = Diagnostics.LastError(out int status);
            string expectedEntry = NativeFunctionNames.Names[(int)NativeFunction.TransformGetLocal];
            return FeatureCheck.All(
                thrown,
                FeatureCheck.Equal(
                    "last error status", status, -(int)BindingStatus.EntityNotAlive),
                FeatureCheck.That(
                    message.Contains(expectedEntry, StringComparison.Ordinal),
                    "last error message: actual " + FeatureCheck.Text(message) + ", expected one naming "
                        + expectedEntry));
        });
    }

    private static void ReportCallCount()
    {
        int checks;
        try
        {
            checks = Diagnostics.CallCount(NativeFunction.DiagnosticsCheck);
        }
        catch (NotSupportedException)
        {
            FeatureCheck.Info("FeatureChecklist.call_count", "no call counters in this build");
            return;
        }
        FeatureCheck.Run("FeatureChecklist.call_count", () =>
            FeatureCheck.AtLeast("diagnostics_check calls after frame 1", checks, 1.0f));
    }

    private static void ReportTimeScale()
    {
        FeatureCheck.Run("FeatureChecklist.time_scale", () =>
        {
            float scale = Time.TimeScale;
            Time.TimeScale = scale;
            string? refused = FeatureCheck.Throws<ArgumentOutOfRangeException>(
                "Time.TimeScale = -1", () => Time.TimeScale = -1.0f);
            return FeatureCheck.All(
                refused,
                FeatureCheck.Equal("time scale read after the set", Time.TimeScale, scale),
                FeatureCheck.That(Time.UnscaledDeltaTime >= 0.0f, "unscaled delta time is negative"));
        });
    }

    private static void ReportMustNotRunIdle()
    {
        Entity disabled = Entity.Find(DisabledName);
        FeatureCheck.Run("FeatureChecklist.must_not_run_idle", () =>
        {
            if (!disabled.IsAlive)
            {
                return "entity '" + DisabledName + "' not found";
            }
            MustNotRun? script = disabled.GetScript<MustNotRun>();
            if (script == null)
            {
                return DisabledName + " carries no MustNotRun";
            }
            return FeatureCheck.All(
                FeatureCheck.Equal("entity enabled", disabled.Enabled, false),
                FeatureCheck.Equal("script active", script.IsActive, false),
                FeatureCheck.Equal("script started", script.HasStarted, false),
                FeatureCheck.Equal("updates", script.Updates, 0));
        });
    }

    /// <summary>
    /// The C names of the native entries with a call count of 0, comma-separated; a build without counters says so.
    /// </summary>
    private static string UncalledEntries()
    {
        try
        {
            List<string> uncalled = new List<string>();
            for (int index = 0; index < NativeFunctionNames.Names.Length; ++index)
            {
                if (Diagnostics.CallCount((NativeFunction)index) == 0)
                {
                    uncalled.Add(NativeFunctionNames.Names[index]);
                }
            }
            return string.Join(", ", uncalled);
        }
        catch (NotSupportedException)
        {
            return "no call counters in this build";
        }
    }
}
