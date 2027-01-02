using System;
using Conjure.Interop;

namespace Conjure.Runtime;

/// <summary>
/// Fault policy of the callbacks: every exception is logged through native; the third consecutive fault of one callback
/// on one instance disables that callback until reload; a success resets the counter; an exception inside OnCreate or
/// OnReload disables every callback of the instance.
/// </summary>
public static class Guard
{
    public const int ConsecutiveFaultsToDisable = 3;

    public static ushort AllCallbacksMask => (ushort)((1 << (int)ScriptCallback.Count) - 1);

    public static ushort Bit(ScriptCallback callback) => (ushort)(1 << (int)callback);

    /// <summary>
    /// Records a fault; returns true when the callback was just disabled.
    /// </summary>
    public static unsafe bool Report(ScriptBehaviour instance, ScriptCallback callback, Exception exception)
    {
        string className = instance.GetType().FullName ?? instance.GetType().Name;
        string name = NameOf(instance);
        string place = name.Length == 0 ? "" : " on '" + name + "'";
        NativeBridge.Log(LogLevel.Error, className + "." + callback + " threw" + place + ": " + exception);

        if (callback == ScriptCallback.Create || callback == ScriptCallback.Reload)
        {
            instance.DisabledMask = AllCallbacksMask;
            MarkFaulted(instance, callback);
            return true;
        }

        int index = (int)callback;
        byte count = instance.ConsecutiveFaults[index];
        if (count < byte.MaxValue)
        {
            ++count;
        }
        instance.ConsecutiveFaults[index] = count;
        if (count < ConsecutiveFaultsToDisable)
        {
            return false;
        }
        instance.DisabledMask |= Bit(callback);
        // The engine logs the warning, with the entity.
        MarkFaulted(instance, callback);
        return true;
    }

    public static void Succeeded(ScriptBehaviour instance, ScriptCallback callback)
    {
        instance.ConsecutiveFaults[(int)callback] = 0;
    }

    /// <summary>
    /// The name of the instance's entity; "" when it has none, is dead, or the host offers no entity calls.
    /// </summary>
    private static unsafe string NameOf(ScriptBehaviour instance)
    {
        NativeApi* api = NativeBridge.Api;
        return api != null && api->EntityGetName != null ? instance.Entity.Name : "";
    }

    private static unsafe void MarkFaulted(ScriptBehaviour instance, ScriptCallback callback)
    {
        NativeApi* api = NativeBridge.Api;
        if (api != null && api->ScriptMarkFaulted != null && instance.Slot >= 0)
        {
            api->ScriptMarkFaulted(instance.Slot, (byte)callback);
        }
    }
}
