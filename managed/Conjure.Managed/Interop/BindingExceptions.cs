namespace Conjure.Interop;

/// <summary>
/// The entity of the call is not alive (BindingStatus.EntityNotAlive). Predicates never raise it; setters
/// and getters do.
/// </summary>
public sealed class EntityNotAliveException : ConjureNativeException
{
    public EntityNotAliveException(string message)
        : base(BindingStatus.EntityNotAlive, message)
    {
    }
}

/// <summary>
/// The asset the call needs is not resident (BindingStatus.AssetNotLoaded): load it first.
/// </summary>
public sealed class AssetNotLoadedException : ConjureNativeException
{
    public AssetNotLoadedException(string message)
        : base(BindingStatus.AssetNotLoaded, message)
    {
    }
}
