using System;
using System.Numerics;
using Conjure.Interop;

namespace Conjure;

// Mirrors engine::frame_sample as the diagnostics_frame_stats entry reports it.
/// <summary>
/// One frame's timing sample.
/// </summary>
public readonly unsafe struct FrameStats
{
    private readonly FrameStatsBlock _block;

    internal FrameStats(in FrameStatsBlock block)
    {
        _block = block;
    }

    public const int PhaseCount = 10;

    public float FrameMs => _block.FrameMs;

    public float SubmitMs => _block.SubmitMs;

    public uint FixedSteps => _block.FixedSteps;

    public uint JobsExecuted => _block.JobsExecuted;

    public ulong FrameMemoryHighWater => _block.FrameMemoryHighWater;

    /// <summary>
    /// Bytes the main thread allocated on the managed heap during the frame (GC.GetAllocatedBytesForCurrentThread
    /// on the main thread; threads that scripts start are not counted). 0 without a running script host.
    /// </summary>
    public ulong ManagedAllocatedBytes => _block.ManagedAllocatedBytes;

    /// <summary>
    /// The managed heap size after the frame (GC.GetTotalMemory(false)). 0 without a running script host.
    /// </summary>
    public ulong ManagedHeapBytes => _block.ManagedHeapBytes;

    /// <summary>
    /// Garbage collections of any generation during the frame.
    /// </summary>
    public uint ManagedCollections => _block.ManagedCollections;

    /// <summary>
    /// Full (generation 2) garbage collections during the frame.
    /// </summary>
    public uint ManagedFullCollections => _block.ManagedFullCollections;

    /// <summary>
    /// Milliseconds spent in engine phase index 'phase' (0..9, see EnginePhase); ArgumentOutOfRangeException
    /// otherwise.
    /// </summary>
    public float PhaseMs(int phase)
    {
        if (phase < 0 || phase >= PhaseCount)
        {
            throw new ArgumentOutOfRangeException(nameof(phase));
        }
        FrameStatsBlock copy = _block;
        return copy.PhaseMs[phase];
    }

    /// <summary>
    /// Milliseconds spent in the named engine phase.
    /// </summary>
    public float PhaseMs(EnginePhase phase) => PhaseMs((int)phase);
}

/// <summary>
/// The phases the engine runs every frame, in the order it runs them; FrameStats.PhaseMs reports the milliseconds
/// spent in each.
/// </summary>
public enum EnginePhase : byte
{
    FrameBegin,
    FixedUpdate,
    PhysicsStep,
    FixedEnd,
    Update,
    LateUpdate,
    Transform,
    Sync,
    Extract,
    FrameEnd,
}

/// <summary>
/// Scripted diagnostics through the diagnostics_* entries: checks that land in the engine's check registry (the feature
/// tests read them), debug drawing (a silent no-op without a drawer), frame statistics and the native call counters.
/// </summary>
public static unsafe class Diagnostics
{
    /// <summary>
    /// Records a named check with the current frame (ArgumentException for an empty name).
    /// </summary>
    public static void Check(string name, bool passed, string detail = "")
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->DiagnosticsCheck, NativeFunction.DiagnosticsCheck);
        Span<byte> nameScratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Span<byte> detailScratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encodedName = Utf8Marshal.Encode(name, nameScratch);
        Utf8Encoded encodedDetail = Utf8Marshal.Encode(detail, detailScratch);
        fixed (byte* pinnedName = encodedName.Bytes)
        fixed (byte* pinnedDetail = encodedDetail.Bytes)
        {
            int status = api->DiagnosticsCheck(
                pinnedName, encodedName.Length, passed ? 1 : 0, pinnedDetail, encodedDetail.Length);
            NativeCheck.ThrowIfFailed(status, NativeFunction.DiagnosticsCheck);
        }
    }

    /// <summary>
    /// The main thread's last native error: the message ("" when none) and its status (0 when none).
    /// </summary>
    public static string LastError(out int status) => NativeCheck.ReadLastError(out status);

    /// <summary>
    /// The latest frame sample (NotSupportedException when the engine keeps no statistics).
    /// </summary>
    public static FrameStats Stats
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->DiagnosticsFrameStats, NativeFunction.DiagnosticsFrameStats);
            FrameStatsBlock block = default;
            NativeCheck.ThrowIfFailed(api->DiagnosticsFrameStats(&block), NativeFunction.DiagnosticsFrameStats);
            return new FrameStats(in block);
        }
    }

    /// <summary>
    /// How many times the native entry has been called since the counters were last reset
    /// (NotSupportedException in a Distribution build, which keeps no counters).
    /// </summary>
    public static int CallCount(NativeFunction function)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->DiagnosticsCallCount, NativeFunction.DiagnosticsCallCount);
        int status = api->DiagnosticsCallCount((int)function);
        NativeCheck.ThrowIfFailed(status, NativeFunction.DiagnosticsCallCount);
        return status;
    }

    /// <summary>
    /// Debug drawing in world space through the engine's debug lines; 'seconds' of 0 means this frame only, a
    /// positive value keeps the shape for that long. Colours are packed RGBA8. Every call is validated (an
    /// invalid argument throws) and then drawn in Debug and Development builds, the editor included, when a
    /// renderer runs; it is a silent no-op in Distribution and without a renderer (rendering disabled or
    /// compiled out).
    /// A timed shape that would exceed 1,048,576 queued vertices in its depth mode is dropped whole,
    /// with one warning in the log when drops begin.
    /// </summary>
    public static class Draw
    {
        /// <summary>
        /// A line from a to b, hidden behind geometry. Silent no-op in Distribution and without a renderer.
        /// </summary>
        public static void Line(Vector3 a, Vector3 b, Color color, float seconds = 0.0f)
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->DiagnosticsDrawLine, NativeFunction.DiagnosticsDrawLine);
            NativeCheck.ThrowIfFailed(api->DiagnosticsDrawLine(&a, &b, Pack(color), seconds), NativeFunction.DiagnosticsDrawLine);
        }

        /// <summary>
        /// The twelve edges of a box of halfExtents around center, rotated by rotation, hidden behind geometry.
        /// Silent no-op in Distribution and without a renderer.
        /// </summary>
        public static void Box(Vector3 center, Vector3 halfExtents, Quaternion rotation, Color color, float seconds = 0.0f)
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->DiagnosticsDrawBox, NativeFunction.DiagnosticsDrawBox);
            NativeCheck.ThrowIfFailed(
                api->DiagnosticsDrawBox(&center, &halfExtents, &rotation, Pack(color), seconds),
                NativeFunction.DiagnosticsDrawBox);
        }

        /// <summary>
        /// Three great circles of a sphere (radius finite and at least 0), hidden behind geometry. Silent no-op in
        /// Distribution and without a renderer.
        /// </summary>
        public static void Sphere(Vector3 center, float radius, Color color, float seconds = 0.0f)
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->DiagnosticsDrawSphere, NativeFunction.DiagnosticsDrawSphere);
            NativeCheck.ThrowIfFailed(
                api->DiagnosticsDrawSphere(&center, radius, Pack(color), seconds),
                NativeFunction.DiagnosticsDrawSphere);
        }

        /// <summary>
        /// Debug text drawn as lines of a small built-in stroke font, facing the main camera and drawn on top of
        /// the scene: each line centred horizontally on position with the first baseline through it, a new line
        /// below for each '\n'. It is 14 pixels high times the monitor's UI scale (21 at 150 %) at any distance,
        /// measured against the window's height: a picture smaller than the window, such as the editor's Game
        /// panel, shows it smaller in proportion, and the editor's Scene view shows it facing the main camera, not
        /// the Scene view's own. Printable ASCII only: lowercase is drawn as uppercase and any other character as
        /// '?'. Text over 1024 UTF-8 bytes is cut. Text at or behind the main camera is not drawn; this-frame text
        /// while no enabled camera exists, and text beyond 64 KiB of queued text, is dropped. Silent no-op in
        /// Distribution and without a renderer.
        /// </summary>
        public static void Text(Vector3 position, string text, Color color, float seconds = 0.0f)
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->DiagnosticsDrawText, NativeFunction.DiagnosticsDrawText);
            Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
            Utf8Encoded encoded = Utf8Marshal.Encode(text, scratch);
            fixed (byte* pinned = encoded.Bytes)
            {
                NativeCheck.ThrowIfFailed(
                    api->DiagnosticsDrawText(&position, pinned, encoded.Length, Pack(color), seconds),
                    NativeFunction.DiagnosticsDrawText);
            }
        }

        // The packing marshal::rgba_to_color reads.
        /// <summary>
        /// RGBA8 with red in the top byte.
        /// </summary>
        public static uint Pack(Color color)
        {
            return ((uint)Channel(color.R) << 24) | ((uint)Channel(color.G) << 16) | ((uint)Channel(color.B) << 8) | Channel(color.A);
        }

        private static byte Channel(float value)
        {
            if (!(value > 0.0f))
            {
                return 0;
            }
            if (value >= 1.0f)
            {
                return 255;
            }
            return (byte)(value * 255.0f + 0.5f);
        }
    }
}
