using System;

namespace Conjure.Interop;

/// <summary>
/// A bindings entry failed with a status that has no closer .NET exception. Status is the native code; Message is
/// "&lt;entry&gt;: &lt;detail&gt;" from the last-error buffer.
/// </summary>
public class ConjureNativeException : Exception
{
    public ConjureNativeException(BindingStatus status, string message)
        : base(message)
    {
        Status = status;
    }

    /// <summary>
    /// The engine's code for the failure.
    /// </summary>
    public BindingStatus Status { get; }
}
