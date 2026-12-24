using System;
using System.Collections.Generic;
using Conjure.Interop;

namespace Conjure.Runtime;

// The event subscriptions of docs/design/19_ui_system.md 8.5 and 8.6.
/// <summary>
/// The game UI's event subscriptions: a table of handlers indexed by slot and generation, the two numbers native keeps
/// for each subscription instead of a delegate. Dispatch runs each delivery's handler and writes its record's status;
/// three consecutive faults disable that subscription only, and a success resets its count. Every handler is dropped
/// before the game assembly unloads, so none keeps its load context alive. Main thread only.
/// </summary>
internal static unsafe class UiDispatcher
{
    private struct Entry
    {
        public uint Generation;
        public bool Live;
        public bool Disabled;
        public byte Faults;
        public ulong Native;
        public ScriptBehaviour? Owner;
        public UiEventInvoker? Invoker;
    }

    private static Entry[] _entries = new Entry[16];
    private static uint _used;
    private static readonly Stack<uint> _free = new Stack<uint>();

    /// <summary>
    /// Subscribes 'invoker' to the event or Changed member at index 'member' of the contract 'contractHash' on
    /// 'instance', for 'owner': a free slot is taken and native keeps its slot and generation. Throws
    /// InvalidOperationException for an owner that is destroyed, and the UI exceptions native's refusal maps to.
    /// </summary>
    public static UiSubscription Subscribe(
        ScriptBehaviour owner,
        UiInstance instance,
        ulong contractHash,
        int member,
        UiEventInvoker invoker
    )
    {
        if (owner.Slot < 0)
        {
            throw new InvalidOperationException("a UI event handler's owner must be a script that is not destroyed");
        }
        uint slot = Reserve();
        uint generation = _entries[slot].Generation;
        ulong native;
        try
        {
            native = instance.Subscribe(contractHash, member, slot, generation);
        }
        catch
        {
            _free.Push(slot);
            throw;
        }
        ref Entry entry = ref _entries[slot];
        entry.Live = true;
        entry.Disabled = false;
        entry.Faults = 0;
        entry.Native = native;
        entry.Owner = owner;
        entry.Invoker = invoker;
        (owner.UiSubscriptions ??= new List<uint>()).Add(slot);
        return new UiSubscription(slot, generation);
    }

    /// <summary>
    /// True while the subscription in 'slot' of 'generation' lives and its handler is not disabled.
    /// </summary>
    public static bool IsActive(uint slot, uint generation)
    {
        return IsCurrent(slot, generation) && !_entries[slot].Disabled;
    }

    /// <summary>
    /// Ends the subscription natively, then frees its slot; one that is already gone is no error.
    /// </summary>
    public static void Dispose(uint slot, uint generation)
    {
        if (!IsCurrent(slot, generation))
        {
            return;
        }
        UiInstance.Unsubscribe(_entries[slot].Native);
        Release(slot);
    }

    /// <summary>
    /// Ends every subscription 'owner' made: the script is being destroyed.
    /// </summary>
    public static void DisposeOwned(ScriptBehaviour owner)
    {
        List<uint>? slots = owner.UiSubscriptions;
        if (slots == null)
        {
            return;
        }
        owner.UiSubscriptions = null;
        foreach (uint slot in slots)
        {
            UnsubscribeQuietly(_entries[slot].Native);
            _entries[slot].Owner = null;
            Release(slot);
        }
    }

    /// <summary>
    /// Ends every subscription: the game assembly is about to unload, or the runtime shuts down.
    /// </summary>
    public static void DropAll()
    {
        for (uint slot = 0; slot < _used; ++slot)
        {
            if (!_entries[slot].Live)
            {
                continue;
            }
            UnsubscribeQuietly(_entries[slot].Native);
            ScriptBehaviour? owner = _entries[slot].Owner;
            if (owner != null)
            {
                owner.UiSubscriptions = null;
            }
            _entries[slot].Owner = null;
            Release(slot);
        }
    }

    /// <summary>
    /// Answers every record of one dispatch_ui_events call in order, writing each status as it goes: a PENDING
    /// record runs its handler (DELIVERED, FAULTED or DISABLED) or finds its subscription gone (TARGET_GONE); a
    /// RELEASED record frees its slot and stays RELEASED. Returns the number of handlers that returned.
    /// </summary>
    public static int Dispatch(UiEventRecord* records, int count, ReadOnlySpan<byte> payload)
    {
        int returned = 0;
        for (int index = 0; index < count; ++index)
        {
            UiEventRecord* record = records + index;
            if (record->Status == (byte)UiEventStatus.Released)
            {
                if (IsCurrent(record->Subscription, record->SubscriptionGeneration))
                {
                    Release(record->Subscription);
                }
                continue;
            }
            if (record->Status != (byte)UiEventStatus.Pending)
            {
                continue;
            }
            UiEventStatus status = Deliver(record, payload);
            if (status == UiEventStatus.Delivered)
            {
                ++returned;
            }
            record->Status = (byte)status;
        }
        return returned;
    }

    private static UiEventStatus Deliver(UiEventRecord* record, ReadOnlySpan<byte> payload)
    {
        uint slot = record->Subscription;
        uint generation = record->SubscriptionGeneration;
        if (!IsCurrent(slot, generation))
        {
            return UiEventStatus.TargetGone;
        }
        if (_entries[slot].Disabled)
        {
            return UiEventStatus.Disabled;
        }
        ScriptBehaviour owner = _entries[slot].Owner!;
        UiEventInvoker invoker = _entries[slot].Invoker!;
        UiEventInfo info =
            new UiEventInfo(new UiInstance(record->Instance), record->Player, (UiChangeMethod)record->Method);
        ReadOnlySpan<byte> bytes = (ulong)record->PayloadOffset + record->PayloadSize <= (ulong)payload.Length
            ? payload.Slice((int)record->PayloadOffset, (int)record->PayloadSize)
            : ReadOnlySpan<byte>.Empty;
        using ScriptCall caller = new ScriptCall(owner.ClassInfo);
        try
        {
            invoker.Invoke(info, bytes);
        }
        catch (Exception exception)
        {
            return Fault(slot, generation, owner, invoker, exception);
        }
        // The handler may have disposed its own subscription, and its subscriptions may have grown the table.
        if (IsCurrent(slot, generation))
        {
            _entries[slot].Faults = 0;
        }
        return UiEventStatus.Delivered;
    }

    private static UiEventStatus Fault(
        uint slot,
        uint generation,
        ScriptBehaviour owner,
        UiEventInvoker invoker,
        Exception exception
    )
    {
        string handler = invoker.HandlerName;
        string ownerName = owner.GetType().FullName ?? owner.GetType().Name;
        NativeBridge.Log(LogLevel.Error, "UI event handler " + handler + " of " + ownerName + " threw: " + exception);
        if (!IsCurrent(slot, generation))
        {
            return UiEventStatus.Faulted;
        }
        ref Entry entry = ref _entries[slot];
        ++entry.Faults;
        if (entry.Faults < Guard.ConsecutiveFaultsToDisable)
        {
            return UiEventStatus.Faulted;
        }
        entry.Disabled = true;
        NativeBridge.Log(
            LogLevel.Warn,
            "UI event handler " + handler + " of " + ownerName + " disabled after " + entry.Faults
                + " consecutive faults"
        );
        return UiEventStatus.Disabled;
    }

    private static bool IsCurrent(uint slot, uint generation)
    {
        return slot < _used && _entries[slot].Live && _entries[slot].Generation == generation;
    }

    private static uint Reserve()
    {
        if (_free.Count > 0)
        {
            return _free.Pop();
        }
        if (_used == _entries.Length)
        {
            Array.Resize(ref _entries, _entries.Length * 2);
        }
        uint slot = _used++;
        _entries[slot].Generation = 1;
        return slot;
    }

    // Frees the slot for reuse; a new generation makes every record naming the old one TARGET_GONE.
    private static void Release(uint slot)
    {
        ref Entry entry = ref _entries[slot];
        entry.Owner?.UiSubscriptions?.Remove(slot);
        uint next = entry.Generation == uint.MaxValue ? 1 : entry.Generation + 1;
        entry = default;
        entry.Generation = next;
        _free.Push(slot);
    }

    private static void UnsubscribeQuietly(ulong native)
    {
        NativeApi* api = NativeBridge.Api;
        if (api != null && api->UiUnsubscribe != null)
        {
            _ = api->UiUnsubscribe(native);
        }
    }
}

/// <summary>
/// Calls one subscription's typed handler: reads the arguments from the record, then runs it.
/// </summary>
internal abstract class UiEventInvoker
{
    public abstract string HandlerName { get; }

    public abstract void Invoke(in UiEventInfo info, ReadOnlySpan<byte> payload);
}

internal sealed class UiEventInvoker<TArgs> : UiEventInvoker
    where TArgs : struct, IUiEventArgs<TArgs>
{
    private readonly UiHandler<TArgs> _handler;

    public UiEventInvoker(UiHandler<TArgs> handler)
    {
        _handler = handler;
    }

    public override string HandlerName => (_handler.Method.DeclaringType?.FullName ?? "?") + "." + _handler.Method.Name;

    public override void Invoke(in UiEventInfo info, ReadOnlySpan<byte> payload)
    {
        TArgs args = TArgs.Read(info, payload);
        _handler(in args);
    }
}
