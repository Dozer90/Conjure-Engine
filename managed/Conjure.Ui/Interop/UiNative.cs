namespace Conjure.Interop;

/// <summary>
/// The table of native entries Conjure.Managed hands this assembly at the handshake; null before it. It is handed over
/// instead of exported so that Conjure.Ui holds no [UnmanagedCallersOnly] entry of its own.
/// </summary>
internal static unsafe class UiNative
{
    internal static UiNativeApi* Api;

    /// <summary>
    /// The layout hash this assembly was generated with. Conjure.Managed compares it with the one it was built against,
    /// so a Conjure.Ui.dll from another build of the table is refused.
    /// </summary>
    internal static ulong LayoutHash => UiNativeApi.ExpectedLayoutHash;
}
