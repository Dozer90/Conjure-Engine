using System;
using Conjure.Interop;
using Conjure.Runtime;

namespace Conjure;

/// <summary>
/// Frame timing, read from the shared frame block.
/// </summary>
public static unsafe class Time
{
    private static FrameBlock* Frame => NativeBridge.Frame;

    /// <summary>
    /// Seconds since the engine started, scaled by TimeScale. The frame's time: it does not advance between the
    /// fixed steps of one frame.
    /// </summary>
    public static double Seconds => Frame == null ? 0.0 : Frame->TimeSeconds;

    /// <summary>
    /// Seconds of simulation since startup, measured at the end of the last completed physics step.
    /// Inside a trigger or collision callback this gives the end of the contact's own step, even if the
    /// callback arrives later. Two cars crossing the line in the same step tie.
    /// </summary>
    public static double PhysicsSeconds
    {
        get
        {
            ulong stepEnd = ScriptCall.ContactStepEnd;
            return (stepEnd == 0 ? FixedStepIndex : stepEnd) * (double)FixedDeltaTime;
        }
    }

    public static double UnscaledSeconds => Frame == null ? 0.0 : Frame->UnscaledTimeSeconds;

    /// <summary>
    /// Seconds of the current frame (or of the fixed step inside OnFixedUpdate).
    /// </summary>
    public static float DeltaTime => Frame == null ? 0.0f : Frame->DeltaTime;

    public static float FixedDeltaTime => Frame == null ? 0.0f : Frame->FixedDeltaTime;

    /// <summary>
    /// How fast game time runs: 1 is real time, 0.5 half speed, 0 stops it (a pause: DeltaTime is 0 and no fixed
    /// step runs, while OnUpdate still runs and UnscaledDeltaTime keeps moving, so a pause menu still works). A set
    /// applies from the next frame on; the frame that sets it keeps its own scale, but reading TimeScale in that frame
    /// already gives the new value. In the editor, Play and Stop return to the project's time scale. Main thread
    /// only. Throws ArgumentOutOfRangeException for a negative value or one that is not a number or infinite; nothing
    /// changes then.
    /// </summary>
    public static float TimeScale
    {
        // Native keeps the scale the next frame runs at in the frame block: the set below, and the editor's Play and
        // Stop, move it at once.
        get => Frame == null ? 1.0f : Frame->PendingTimeScale;
        set
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->TimeSetScale, NativeFunction.TimeSetScale);
            // The rules live in one place, time_set_scale, whose message names the value.
            int status = api->TimeSetScale(value);
            if (NativeCheck.Is(status, BindingStatus.InvalidArgument))
            {
                throw new ArgumentOutOfRangeException(nameof(value), NativeCheck.ReadLastError(out _));
            }
            NativeCheck.ThrowIfFailed(status, NativeFunction.TimeSetScale);
        }
    }

    /// <summary>
    /// Real seconds of the current frame, before TimeScale (clamped like DeltaTime). It keeps moving while TimeScale is
    /// 0, so menus, fades and timers of a paused game can run on it.
    /// </summary>
    public static float UnscaledDeltaTime => Frame == null ? 0.0f : Frame->UnscaledDeltaTime;

    public static ulong FrameIndex => Frame == null ? 0 : Frame->FrameIndex;

    /// <summary>
    /// Fixed steps run since startup. Inside OnFixedUpdate and the collision callbacks it is the running step's
    /// index (the steps completed before it), so it differs between the fixed steps of one frame; from Update on
    /// it counts every step of the frame.
    /// </summary>
    public static uint FixedStepIndex => Frame == null ? 0 : Frame->FixedStepIndex;

    /// <summary>
    /// The phase being run (ScriptPhase.Count outside a script phase).
    /// </summary>
    public static ScriptPhase CurrentPhase => Frame == null ? ScriptPhase.Count : (ScriptPhase)Frame->CurrentPhase;

    public static bool InPlayMode => Frame != null && Frame->InPlayMode != 0;
}
