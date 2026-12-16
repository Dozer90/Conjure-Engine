using Conjure.Interop;

namespace Conjure;

/// <summary>
/// A generated UI facade does not match the screen it was used on (BindingStatus.ContractMismatch): the screen's
/// members changed since the facade was generated. The message names the asset and the members that differ;
/// regenerating the facades fixes it.
/// </summary>
public sealed class UiContractMismatchException : ConjureNativeException
{
    /// <summary>
    /// Creates the exception with the engine's message, which names the asset and the members that differ.
    /// </summary>
    public UiContractMismatchException(string message)
        : base(BindingStatus.ContractMismatch, message)
    {
    }
}
