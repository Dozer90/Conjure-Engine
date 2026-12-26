using System;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The running game's window, on the main thread. In Play these settings start at the project's
/// values and last until Stop. They never resize or rename the editor. Use Screen for picture pixels.
/// </summary>
public static unsafe class GameWindow
{
    private static string? _title;
    private static (int Width, int Height)? _size;
    private static (int Width, int Height)? _pendingSize;
    private static bool? _fullscreen;
    private static bool _explained;

    internal static void Reset()
    {
        _title = null;
        _size = null;
        _pendingSize = null;
        _fullscreen = null;
        _explained = false;
    }

    private static bool InPlay(int result, NativeFunction function)
    {
        NativeCheck.ThrowIfFailed(result, function);
        if (result == 0)
        {
            return false;
        }
        if (!_explained)
        {
            _explained = true;
            NativeBridge.Log(LogLevel.Warn,
                "GameWindow changes last until Stop. They do not change the editor window.");
        }
        return true;
    }

    private static (int Width, int Height, bool Fullscreen) State()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->WindowGetState, NativeFunction.WindowGetState);
        int width = 0;
        int height = 0;
        int full = 0;
        int result = api->WindowGetState(&width, &height, &full);
        NativeCheck.ThrowIfFailed(result, NativeFunction.WindowGetState);
        return (width, height, full != 0);
    }

    /// <summary>
    /// Switch borderless fullscreen on or off. The monitor under the window centre is used when available.
    /// For example, GameWindow.IsFullscreen = true.
    /// </summary>
    public static bool IsFullscreen
    {
        get
        {
            NativeBridge.EnsureMainThread();
            return _fullscreen ?? State().Fullscreen;
        }
        set
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->WindowSetFullscreen, NativeFunction.WindowSetFullscreen);
            if (InPlay(api->WindowSetFullscreen(value ? 1 : 0), NativeFunction.WindowSetFullscreen))
            {
                _fullscreen = value;
            }
            if (!value && _pendingSize is { } pending)
            {
                Size = pending;
                _pendingSize = null;
            }
        }
    }

    /// <summary>
    /// Width and height in logical window units. For example, GameWindow.Size = (1280, 720).
    /// Use positive dimensions. While fullscreen, the last different size you assign takes effect when you
    /// leave fullscreen. Assigning the current size does nothing. While minimised, reads return the last
    /// windowed size.
    /// </summary>
    public static (int Width, int Height) Size
    {
        get
        {
            NativeBridge.EnsureMainThread();
            if (_size is { } size)
            {
                return size;
            }
            var state = State();
            return (state.Width, state.Height);
        }
        set
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->WindowSetSize, NativeFunction.WindowSetSize);
            if (value.Width <= 0 || value.Height <= 0)
            {
                throw new ArgumentOutOfRangeException(nameof(value), "Window dimensions must be positive.");
            }
            var state = State();
            bool fullscreen = _fullscreen ?? state.Fullscreen;
            bool unchanged = value == (_size ?? (state.Width, state.Height));
            // The native entry also checks for a no-op, including while fullscreen. Keep the same call
            // path for the game's window and Play so invalid or unavailable writes still report errors.
            int result = api->WindowSetSize(value.Width, value.Height);
            if (unchanged)
            {
                NativeCheck.ThrowIfFailed(result, NativeFunction.WindowSetSize);
                return;
            }
            bool play = InPlay(result, NativeFunction.WindowSetSize);
            if (fullscreen)
            {
                _pendingSize = value;
            }
            else if (play)
            {
                _size = value;
            }
        }
    }

    /// <summary>The text in the window's title bar. For example, GameWindow.Title = "Sky Garden".</summary>
    public static string Title
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            if (_title != null)
            {
                return _title;
            }
            NativeBridge.Require(api->WindowGetTitle, NativeFunction.WindowGetTitle);
            string title = Utf8Marshal.ReadNeeded(0, static (int _, byte* buffer, int capacity) =>
                NativeBridge.Api->WindowGetTitle(buffer, capacity), out int status);
            NativeCheck.ThrowIfFailed(status, NativeFunction.WindowGetTitle);
            return title;
        }
        set
        {
            ArgumentNullException.ThrowIfNull(value);
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->WindowSetTitle, NativeFunction.WindowSetTitle);
            Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
            Utf8Encoded encoded = Utf8Marshal.Encode(value, scratch);
            fixed (byte* pinned = encoded.Bytes)
            {
                if (InPlay(api->WindowSetTitle(pinned, encoded.Length), NativeFunction.WindowSetTitle))
                {
                    _title = value;
                }
            }
        }
    }
}
