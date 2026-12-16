using Conjure.Interop;

namespace Conjure;

/// <summary>
/// A write to a UI member the writer may not change (BindingStatus.ReadOnly), such as game code setting a value the
/// screen itself produces. The message names the member.
/// </summary>
public sealed class UiReadOnlyException : ConjureNativeException
{
    /// <summary>
    /// Creates the exception with the engine's message, which names the member.
    /// </summary>
    public UiReadOnlyException(string message)
        : base(BindingStatus.ReadOnly, message)
    {
    }
}
