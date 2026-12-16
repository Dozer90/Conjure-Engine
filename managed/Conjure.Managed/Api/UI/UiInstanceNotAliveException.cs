using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The UI instance a call names no longer exists (BindingStatus.InstanceNotAlive).
/// </summary>
public sealed class UiInstanceNotAliveException : ConjureNativeException
{
    /// <summary>
    /// Creates the exception with the engine's message, which says which call found the instance gone.
    /// </summary>
    public UiInstanceNotAliveException(string message)
        : base(BindingStatus.InstanceNotAlive, message)
    {
    }
}
