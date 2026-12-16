using System;

namespace Conjure;

/// <summary>
/// The registered instances of the game's UI, reached as UI.Instances. The editor generates one property per
/// registration of the project's UI registry (UI.Instances.Hud), each a call of Get with the registration's name.
/// </summary>
public readonly struct UiInstances
{
    /// <summary>
    /// The instance registered under the UTF-8 'name', wrapped in the facade T. Never throws for an unknown name: the
    /// facade's IsValid is then false and its members throw UiInstanceNotAliveException. One native call.
    /// </summary>
    public T Get<T>(ReadOnlySpan<byte> name)
        where T : struct, IUiContract<T>
    {
        return T.Wrap(UiInstance.FindRegistered(name));
    }
}
