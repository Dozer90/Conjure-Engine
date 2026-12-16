using System;

namespace Conjure.Interop;

/// <summary>
/// The statuses a UI script can meet, as the exceptions of this assembly. Conjure.Managed's NativeCheck asks here
/// first, so game code and UI code catch the same type for one status.
/// </summary>
internal static class UiStatusMapping
{
    /// <summary>
    /// The exception of a UI status; null for any other status.
    /// </summary>
    internal static Exception? Create(BindingStatus status, string message)
    {
        return status switch
        {
            BindingStatus.ReadOnly => new UiReadOnlyException(message),
            _ => null,
        };
    }
}
