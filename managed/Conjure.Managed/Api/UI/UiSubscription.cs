using System;
using Conjure.Runtime;

namespace Conjure;

/// <summary>
/// The token of one UI event subscription. Dispose ends it; disposing it again, or after its instance or owner went,
/// does nothing.
/// </summary>
public readonly struct UiSubscription : IDisposable
{
    internal UiSubscription(uint slot, uint generation)
    {
        Slot = slot;
        Generation = generation;
    }

    internal uint Slot { get; }

    internal uint Generation { get; }

    /// <summary>
    /// True while the handler runs for new occurrences: not disposed, not released with its instance or owner and
    /// not disabled after three faults in a row.
    /// </summary>
    public bool IsActive => UiDispatcher.IsActive(Slot, Generation);

    /// <summary>
    /// Ends the subscription: no later occurrence reaches the handler, and one already taken this frame is skipped.
    /// </summary>
    public void Dispose()
    {
        UiDispatcher.Dispose(Slot, Generation);
    }
}
