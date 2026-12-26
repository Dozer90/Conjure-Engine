using System;
using System.Collections.Generic;
using Conjure.Interop;
using Conjure.Runtime;

namespace Conjure;

/// <summary>
/// A call scheduled by a script with After or Every. Copies of the handle control the same call.
/// Use it on the main thread. It ends with the script, Play or a script reload.
/// </summary>
public readonly struct Timer
{
    private static readonly List<Entry> Pending = new();
    private readonly Entry? _entry;

    private Timer(Entry entry) => _entry = entry;

    /// <summary>Whether the call is still scheduled, including while its owner is inactive.</summary>
    public bool IsRunning => _entry?.Callback != null;

    /// <summary>Cancel the call. Calling Stop again has no effect.</summary>
    public void Stop()
    {
        if (IsRunning)
        {
            NativeBridge.EnsureMainThread();
            _entry!.Stop();
        }
    }

    // Owner links make removal proportional to this script's timers even when an entire scene is unloaded.
    // A stopped entry in the frame list (or a retained handle) cannot keep the game assembly alive.
    internal sealed class Entry
    {
        internal ScriptBehaviour? Owner;
        internal Action? Callback;
        internal double Remaining;
        internal double Interval;
        internal bool Unscaled;
        internal Entry? Previous;
        internal Entry? Next;

        internal void Stop()
        {
            if (Owner == null)
            {
                return;
            }
            if (Previous == null)
            {
                Owner.Timers = Next;
            }
            else
            {
                Previous.Next = Next;
            }
            if (Next != null)
            {
                Next.Previous = Previous;
            }
            Owner = null;
            Callback = null;
            Previous = null;
            Next = null;
        }
    }

    internal static Timer Schedule(ScriptBehaviour owner, float seconds, Action callback, bool unscaled, bool repeat)
    {
        NativeBridge.EnsureMainThread();
        ArgumentNullException.ThrowIfNull(callback);
        if (!float.IsFinite(seconds) || seconds < 0 || (repeat && seconds == 0))
        {
            throw new ArgumentOutOfRangeException(nameof(seconds));
        }
        if (owner.Slot < 0)
        {
            throw new InvalidOperationException("Start timers from OnCreate or a later callback.");
        }
        if ((owner.DisabledMask & Guard.Bit(ScriptCallback.Timer)) != 0)
        {
            return default;
        }
        Entry entry = new()
        {
            Owner = owner,
            Callback = callback,
            Remaining = seconds,
            Interval = repeat ? seconds : 0,
            Unscaled = unscaled,
            Next = owner.Timers,
        };
        if (entry.Next != null)
        {
            entry.Next.Previous = entry;
        }
        owner.Timers = entry;
        Pending.Add(entry);
        return new Timer(entry);
    }

    internal static void EndOwned(ScriptBehaviour owner)
    {
        while (owner.Timers != null)
        {
            owner.Timers.Stop();
        }
    }

    internal static void Clear(bool reload)
    {
        int stopped = 0;
        foreach (Entry entry in Pending)
        {
            if (entry.Callback != null)
            {
                entry.Stop();
                ++stopped;
            }
        }
        Pending.Clear();
        if (reload && stopped != 0)
        {
            string noun = stopped == 1 ? "timer" : "timers";
            NativeBridge.Log(LogLevel.Warn, $"{stopped} {noun} ended on script reload. Restart them in OnReload.");
        }
    }

    internal static int Count => Pending.Count;

    internal static void Advance(int count, float deltaTime)
    {
        // A timer started inside this pass waits for the next Update. Cancellation takes effect immediately.
        for (int i = 0; i < count; ++i)
        {
            Entry entry = Pending[i];
            ScriptBehaviour? owner = entry.Owner;
            if (owner == null || !owner.Active || !owner.Started)
            {
                continue;
            }
            if ((owner.DisabledMask & Guard.Bit(ScriptCallback.Timer)) != 0)
            {
                EndOwned(owner);
                continue;
            }
            float step = entry.Unscaled ? Time.UnscaledDeltaTime : deltaTime;
            if (step <= 0)
            {
                continue;
            }
            entry.Remaining -= step;
            if (entry.Remaining > 0)
            {
                continue;
            }
            Action callback = entry.Callback!;
            if (entry.Interval == 0)
            {
                entry.Stop();
            }
            else
            {
                // Only one call for a slow frame. A negative remainder keeps the fraction already elapsed.
                entry.Remaining = entry.Interval + entry.Remaining % entry.Interval;
            }
            using ScriptCall caller = new(owner.ClassInfo);
            try
            {
                callback();
                Guard.Succeeded(owner, ScriptCallback.Timer);
            }
            catch (Exception exception)
            {
                if (Guard.Report(owner, ScriptCallback.Timer, exception))
                {
                    EndOwned(owner);
                }
            }
        }
        Pending.RemoveAll(static entry => entry.Callback == null);
    }
}
