using Conjure.Interop;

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

    public static double UnscaledSeconds => Frame == null ? 0.0 : Frame->UnscaledTimeSeconds;

    /// <summary>
    /// Seconds of the current frame (or of the fixed step inside OnFixedUpdate).
    /// </summary>
    public static float DeltaTime => Frame == null ? 0.0f : Frame->DeltaTime;

    public static float FixedDeltaTime => Frame == null ? 0.0f : Frame->FixedDeltaTime;

    public static float TimeScale => Frame == null ? 1.0f : Frame->TimeScale;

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
