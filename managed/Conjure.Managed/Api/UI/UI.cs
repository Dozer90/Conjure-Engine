using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The game's user interface. Instances reaches the instances of the project's UI registry through the facades the
/// editor generates (UI.Instances.Hud.Health = 80), and ShowScreen presents one. The Captures properties tell
/// gameplay which input the game UI holds this frame, read straight from the shared frame block (no native call), so
/// a game can skip its own handling of that input: a click on a button does not also fire the gun. The UI only ever
/// holds presses, text and scrolling; key and button releases, mouse moves and stick positions always reach Input as
/// well. Every value is false while nothing holds the input, and before the native handshake.
/// </summary>
public static unsafe partial class UI
{
    private static FrameBlock* Frame => NativeBridge.Frame;

    /// <summary>
    /// The registered instances of the game's UI: each registration of the project's UI registry is a property of
    /// it, generated with the facades (UI.Instances.Hud). Every access is one native lookup, so code on a hot path
    /// keeps the facade it returns. An unknown name gives a facade whose IsValid is false.
    /// </summary>
    public static UiInstances Instances => default;

    /// <summary>
    /// Shows 'screen' as the game's screen: at the start of the next SYNC it replaces the screen shown before, at
    /// once, and that screen is hidden and kept. Showing the shown screen again changes nothing. Throws
    /// UiInstanceNotAliveException when the instance is gone.
    /// </summary>
    public static void ShowScreen<T>(in T screen)
        where T : struct, IUiContract<T>
    {
        screen.Instance.ShowScreen();
    }

    private static bool Present(UiInstance instance, int operation)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiPresent, NativeFunction.UiPresent);
        int status = api->UiPresent(instance.Handle, operation);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiPresent);
        return status != 0;
    }

    /// <summary>
    /// Opens a menu over the current screen at the next sync. The game decides whether to pause.
    /// </summary>
    public static void PushModal<T>(in T menu)
        where T : struct, IUiContract<T>
    {
        Present(menu.Instance, 0);
    }

    /// <summary>
    /// Closes the top menu. Returns false when there is no menu to close.
    /// </summary>
    public static bool PopModal() => Present(default, 1);

    /// <summary>
    /// Closes the expected menu only if it is still on top, including earlier requests this frame.
    /// </summary>
    public static bool PopModal<T>(in T expected)
        where T : struct, IUiContract<T>
    {
        return Present(expected.Instance, 2);
    }

    /// <summary>
    /// Hides a screen or a menu. Hiding a menu also closes the menus it opened. Their values are kept.
    /// </summary>
    public static void Hide<T>(in T document)
        where T : struct, IUiContract<T>
    {
        Present(document.Instance, 3);
    }

    /// <summary>
    /// True while the game UI holds the pointer this frame: the mouse is over one of its interactive elements or under
    /// a blocking modal, a drag it started is still going, or an open popup takes the next press wherever it lands.
    /// </summary>
    public static bool CapturesPointer => Frame != null && (Frame->UiCapture & FrameBlock.UiCapturesPointer) != 0;

    /// <summary>
    /// True while the game UI holds the keyboard this frame, for instance while a text field edits.
    /// </summary>
    public static bool CapturesKeyboard => Frame != null && (Frame->UiCapture & FrameBlock.UiCapturesKeyboard) != 0;

    /// <summary>
    /// True while the game UI holds the gamepads this frame, for instance while a menu that takes the stick is open.
    /// </summary>
    public static bool CapturesGamepad => Frame != null && (Frame->UiCapture & FrameBlock.UiCapturesGamepad) != 0;
}
