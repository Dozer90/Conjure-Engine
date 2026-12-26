using Conjure.Interop;

namespace Conjure;

/// <summary>Control the running game from the main thread.</summary>
public static unsafe class Application
{
    /// <summary>
    /// End the game normally after returning from the script. OnDestroy still runs.
    /// In the editor, Application.Quit() stops Play and keeps the editor open.
    /// </summary>
    public static void Quit()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->ApplicationQuit, NativeFunction.ApplicationQuit);
        NativeCheck.ThrowIfFailed(api->ApplicationQuit(), NativeFunction.ApplicationQuit);
    }
}
