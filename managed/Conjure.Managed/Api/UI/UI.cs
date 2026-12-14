using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The game's user interface. The Captures properties tell gameplay which input the game UI holds this frame, read
/// straight from the shared frame block (no native call), so a game can skip its own handling of that input: a click
/// on a button does not also fire the gun. The UI only ever holds presses, text and scrolling; key and button
/// releases, mouse moves and stick positions always reach Input as well. Every value is false while nothing holds
/// the input, and before the native handshake.
/// </summary>
public static unsafe partial class UI
{
    private static FrameBlock* Frame => NativeBridge.Frame;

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
