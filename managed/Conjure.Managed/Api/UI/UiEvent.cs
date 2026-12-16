using System;
using Conjure.Runtime;

namespace Conjure;

/// <summary>
/// A handler of a UI event: 'args' is valid only while the handler runs.
/// </summary>
public delegate void UiHandler<TArgs>(in TArgs args)
    where TArgs : struct, IUiEventArgs<TArgs>;

/// <summary>
/// The arguments of one UI event, generated nested in the facade that declares the event.
/// </summary>
public interface IUiEventArgs<T>
    where T : struct, IUiEventArgs<T>
{
    /// <summary>
    /// The arguments of one occurrence from its 'info' and its payload bytes.
    /// </summary>
    static abstract T Read(UiEventInfo info, ReadOnlySpan<byte> payload);
}

/// <summary>
/// One event of one UI instance, as a generated facade exposes it (hud.PauseClicked). A subscribed handler runs for
/// each occurrence in the next UPDATE, before the scripts' OnUpdate.
/// </summary>
public readonly struct UiEvent<TArgs>
    where TArgs : struct, IUiEventArgs<TArgs>
{
    private readonly UiInstance _instance;
    private readonly ulong _contractHash;
    private readonly int _member;

    /// <summary>
    /// The event at index 'member' of the contract 'contractHash' on 'instance'.
    /// </summary>
    public UiEvent(UiInstance instance, ulong contractHash, int member)
    {
        _instance = instance;
        _contractHash = contractHash;
        _member = member;
    }

    /// <summary>
    /// Runs 'handler' for each occurrence until the subscription is disposed, its owner is destroyed or the instance
    /// goes; the handler runs whether the subscribing script is active or not. A handler that throws three times in a
    /// row is disabled for this subscription only. A hot reload drops every subscription, so scripts subscribe again in
    /// OnReload. Throws UiInstanceNotAliveException for a gone instance, UiContractMismatchException for a facade
    /// older than its document and InvalidOperationException for an owner that is destroyed. Main thread only.
    /// </summary>
    public UiSubscription Subscribe(ScriptBehaviour owner, UiHandler<TArgs> handler)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(handler);
        return UiDispatcher.Subscribe(owner, _instance, _contractHash, _member, new UiEventInvoker<TArgs>(handler));
    }
}
