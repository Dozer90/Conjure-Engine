using System;
using Conjure;

namespace Conjure.TestScripts;

// The probe of Time.TimeScale, Time.UnscaledDeltaTime and the UI capture flags (19_ui_system.md 4.6, 4.2), driven by
// tests/bindings/test_time_managed.cpp inside a headless application. Numbers are reported in thousandths
// (ProbeSupport.Thousandths) and exceptions by type name (ProbeSupport.Catch).

/// <summary>
/// Update 1 pauses the game (TimeScale = 0) and reads its own write; it also tries the refused scales. Updates 2 and
/// 3 run paused: no fixed step, a zero delta and a moving unscaled delta. Update 3 resumes (TimeScale = 1) and update 4
/// runs at it again. With HalfSpeedOnly set, update 1 only sets TimeScale to 0.5 and nothing resets it; with
/// HalfSpeedOnCreate set, OnCreate does that instead (the editor's play.start case). OnCreate records the scale it
/// reads, every update records the UI capture flags, and update 1 its frame index.
/// </summary>
public sealed class TimeScaleProbe : ScriptBehaviour
{
    public string Errors = "";
    public bool HalfSpeedOnly;
    public bool HalfSpeedOnCreate;
    public int Updates;
    public int ScaleOnCreate = -1;
    public long FirstUpdateFrame = -1;
    public int ScaleBefore = -1;
    public int ReadOwnWrite = -1;
    public int UpdateDelta = -1;
    public string Negative = "";
    public string NotANumber = "";
    public string Infinite = "";
    public int ScaleAfterRefusals = -1;
    public int PausedScale = -1;
    public int PausedDelta = -1;
    public int PausedUnscaledPositive = -1;
    public int FixedWhilePaused;
    public int ResumedScale = -1;
    public string Captures = "";

    protected override void OnCreate()
    {
        ScaleOnCreate = ProbeSupport.Thousandths(Time.TimeScale);
        if (!HalfSpeedOnCreate)
        {
            return;
        }
        try
        {
            Time.TimeScale = 0.5f;
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        if (Updates == 1 || Updates == 2)
        {
            ++FixedWhilePaused;
        }
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        try
        {
            Captures = (UI.CapturesPointer ? "1" : "0") + "," + (UI.CapturesKeyboard ? "1" : "0") + ","
                + (UI.CapturesGamepad ? "1" : "0");
            if (Updates == 1)
            {
                FirstUpdateFrame = (long)Time.FrameIndex;
            }
            if (HalfSpeedOnly || HalfSpeedOnCreate)
            {
                if (Updates == 1)
                {
                    Time.TimeScale = 0.5f;
                    ReadOwnWrite = ProbeSupport.Thousandths(Time.TimeScale);
                }
                return;
            }
            switch (Updates)
            {
                case 1:
                    ScaleBefore = ProbeSupport.Thousandths(Time.TimeScale);
                    UpdateDelta = ProbeSupport.Thousandths(deltaTime);
                    Time.TimeScale = 0.0f;
                    ReadOwnWrite = ProbeSupport.Thousandths(Time.TimeScale);
                    Negative = ProbeSupport.Catch(() => Time.TimeScale = -1.0f);
                    NotANumber = ProbeSupport.Catch(() => Time.TimeScale = float.NaN);
                    Infinite = ProbeSupport.Catch(() => Time.TimeScale = float.PositiveInfinity);
                    ScaleAfterRefusals = ProbeSupport.Thousandths(Time.TimeScale);
                    break;
                case 2:
                    PausedScale = ProbeSupport.Thousandths(Time.TimeScale);
                    PausedDelta = ProbeSupport.Thousandths(Time.DeltaTime);
                    PausedUnscaledPositive = Time.UnscaledDeltaTime > 0.0f ? 1 : 0;
                    break;
                case 3:
                    Time.TimeScale = 1.0f;
                    break;
                case 4:
                    ResumedScale = ProbeSupport.Thousandths(Time.TimeScale);
                    break;
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }
}
