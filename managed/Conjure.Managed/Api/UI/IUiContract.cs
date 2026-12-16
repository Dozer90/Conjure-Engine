namespace Conjure;

/// <summary>
/// A UI document's contract as Game code sees it: the facade the editor generates for each document (a readonly
/// struct over one UiInstance), so the generic <see cref="UI"/> calls take any facade without boxing.
/// </summary>
public interface IUiContract<T>
    where T : struct, IUiContract<T>
{
    /// <summary>
    /// The contract's hash, which every call passes so a facade older than its document fails instead of reaching
    /// the wrong member.
    /// </summary>
    static abstract ulong Hash { get; }

    /// <summary>
    /// The facade over 'instance'.
    /// </summary>
    static abstract T Wrap(UiInstance instance);

    /// <summary>
    /// The instance the facade reads and writes.
    /// </summary>
    UiInstance Instance { get; }
}
