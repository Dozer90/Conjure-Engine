using System;
using System.Numerics;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// Key codes follow GLFW numbering. Input reads the shared frame block without a native call per query.
/// For keys, mouse buttons, and gamepads, Pressed and Released report this frame's changes in OnUpdate.
/// In OnFixedUpdate they report changes since the last fixed step, once for all scripts. A quick tap can
/// make both true while Down is false. Pause, zero time scale, focus loss, and leaving Play clear waiting
/// changes. Mouse movement and scrolling always describe the current frame.
/// </summary>
public static unsafe partial class Input
{
    public const int GamepadCount = 4;

    private const int KeyCount = 512;
    private const int MouseButtonCount = 8;
    private const int GamepadButtonCount = 15;
    private const int GamepadAxisCount = 6;

    private static FrameBlock* Frame => NativeBridge.Frame;

    /// <summary>
    /// True while the key is down, even on the first press.
    /// </summary>
    public static bool IsKeyDown(Key key) => Test(Frame == null ? null : Frame->Input.KeysDown, (int)key);

    /// <summary>
    /// True if the key went down this frame, or since the previous fixed step in OnFixedUpdate.
    /// </summary>
    public static bool IsKeyPressed(Key key) => Test(Frame == null ? null : Frame->Input.KeysPressed, (int)key);

    /// <summary>
    /// True if the key came up this frame, or since the previous fixed step in OnFixedUpdate.
    /// </summary>
    public static bool IsKeyReleased(Key key) => Test(Frame == null ? null : Frame->Input.KeysReleased, (int)key);

    /// <summary>
    /// True while the key is down and IsKeyPressed is false.
    /// </summary>
    public static bool IsKeyHeld(Key key) => IsKeyDown(key) && !IsKeyPressed(key);

    /// <summary>
    /// The cursor position in logical window units, from the top left corner of the game screen (y down). While you
    /// play in the editor that is the corner of the Game view's picture, not of the editor window.
    /// </summary>
    public static Vector2 MousePosition => Frame == null ? Vector2.Zero : new Vector2(Frame->Input.MouseX, Frame->Input.MouseY);

    /// <summary>
    /// MousePosition in game screen pixels (Screen.LogicalToPixels), the coordinates Camera picking and Screen
    /// sprites use.
    /// </summary>
    public static Vector2 MouseScreenPosition => Screen.LogicalToPixels(MousePosition);

    public static Vector2 MouseDelta => Frame == null ? Vector2.Zero : new Vector2(Frame->Input.MouseDx, Frame->Input.MouseDy);

    public static Vector2 ScrollDelta => Frame == null ? Vector2.Zero : new Vector2(Frame->Input.ScrollX, Frame->Input.ScrollY);

    /// <summary>
    /// True while the mouse button is down, even on the first press. False for an invalid button.
    /// </summary>
    public static bool IsMouseButtonDown(MouseButton button) =>
        Frame != null && TestButton(Frame->Input.MouseButtonsDown, (int)button, MouseButtonCount);

    /// <summary>
    /// True if the mouse button went down this frame, or since the previous fixed step in OnFixedUpdate.
    /// False for an invalid button.
    /// </summary>
    public static bool IsMouseButtonPressed(MouseButton button) =>
        Frame != null && TestButton(Frame->Input.MouseButtonsPressed, (int)button, MouseButtonCount);

    /// <summary>
    /// True if the mouse button came up this frame, or since the previous fixed step in OnFixedUpdate.
    /// False for an invalid button.
    /// </summary>
    public static bool IsMouseButtonReleased(MouseButton button) =>
        Frame != null && TestButton(Frame->Input.MouseButtonsReleased, (int)button, MouseButtonCount);

    /// <summary>
    /// True while the mouse button is down and IsMouseButtonPressed is false. False for an invalid button.
    /// </summary>
    public static bool IsMouseButtonHeld(MouseButton button) =>
        IsMouseButtonDown(button) && !IsMouseButtonPressed(button);

    /// <summary>
    /// True when a gamepad is connected in slot 'index' (0..3); false for any other index.
    /// </summary>
    public static bool IsGamepadConnected(int index) =>
        ValidGamepad(index) && Frame->Input.Gamepads[index].Connected != 0;

    /// <summary>
    /// True while the gamepad button is down, even on the first press.
    /// False for an index outside 0..3 or an invalid button.
    /// </summary>
    public static bool IsGamepadButtonDown(int index, GamepadButton button) =>
        ValidGamepad(index) && TestButton(Frame->Input.Gamepads[index].ButtonsDown, (int)button, GamepadButtonCount);

    /// <summary>
    /// True if the gamepad button went down this frame, or since the previous fixed step in OnFixedUpdate.
    /// False for an index outside 0..3 or an invalid button.
    /// </summary>
    public static bool IsGamepadButtonPressed(int index, GamepadButton button) =>
        ValidGamepad(index) && TestButton(Frame->Input.Gamepads[index].ButtonsPressed, (int)button, GamepadButtonCount);

    /// <summary>
    /// True if the gamepad button came up this frame, or since the previous fixed step in OnFixedUpdate.
    /// False for an index outside 0..3 or an invalid button.
    /// </summary>
    public static bool IsGamepadButtonReleased(int index, GamepadButton button) =>
        ValidGamepad(index)
        && TestButton(Frame->Input.Gamepads[index].ButtonsReleased, (int)button, GamepadButtonCount);

    /// <summary>
    /// True while the gamepad button is down and IsGamepadButtonPressed is false.
    /// False for an index outside 0..3 or an invalid button.
    /// </summary>
    public static bool IsGamepadButtonHeld(int index, GamepadButton button) =>
        IsGamepadButtonDown(index, button) && !IsGamepadButtonPressed(index, button);

    /// <summary>
    /// The axis value of gamepad 'index' (sticks in [-1, 1], triggers in [0, 1]); 0 for an index outside 0..3
    /// or a value that names no axis.
    /// </summary>
    public static float GamepadAxis(int index, GamepadAxis axis)
    {
        if (!ValidGamepad(index) || (int)axis < 0 || (int)axis >= GamepadAxisCount)
        {
            return 0.0f;
        }
        return Frame->Input.Gamepads[index].Axes[(int)axis];
    }

    /// <summary>
    /// Reads the left stick on pad 0–3. Returns zero when disconnected or within the circular dead zone.
    /// Outside it, the length scales from zero to one without changing direction. A nonfinite dead zone
    /// or one outside [0, 1) throws ArgumentOutOfRangeException. GamepadAxis still returns raw values.
    /// </summary>
    public static Vector2 LeftStick(int index, float deadZone = 0.15f) =>
        Stick(index, Conjure.GamepadAxis.LeftX, Conjure.GamepadAxis.LeftY, deadZone);

    /// <summary>
    /// Reads the right stick on pad 0–3. Returns zero when disconnected or within the circular dead zone.
    /// Outside it, the length scales from zero to one without changing direction. A nonfinite dead zone
    /// or one outside [0, 1) throws ArgumentOutOfRangeException. GamepadAxis still returns raw values.
    /// </summary>
    public static Vector2 RightStick(int index, float deadZone = 0.15f) =>
        Stick(index, Conjure.GamepadAxis.RightX, Conjure.GamepadAxis.RightY, deadZone);

    private static Vector2 Stick(int index, GamepadAxis x, GamepadAxis y, float deadZone)
    {
        if (!(deadZone >= 0.0f && deadZone < 1.0f))
        {
            throw new ArgumentOutOfRangeException(nameof(deadZone));
        }
        if (!IsGamepadConnected(index))
        {
            return Vector2.Zero;
        }
        Vector2 raw = new Vector2(GamepadAxis(index, x), GamepadAxis(index, y));
        float length = raw.Length();
        if (length <= deadZone || !float.IsFinite(length))
        {
            return Vector2.Zero;
        }
        float strength = (MathF.Min(length, 1.0f) - deadZone) / (1.0f - deadZone);
        return raw / length * strength;
    }

    private static bool ValidGamepad(int index) => Frame != null && index >= 0 && index < GamepadCount;

    // C# masks a uint shift count to five bits, so without the range check (MouseButton)33 would read the bit
    // of MouseButton.Right.
    private static bool TestButton(uint mask, int button, int buttonCount) =>
        button >= 0 && button < buttonCount && (mask & (1u << button)) != 0;

    private static bool Test(ulong* bits, int key)
    {
        if (bits == null || key < 0 || key >= KeyCount)
        {
            return false;
        }
        return ((bits[key >> 6] >> (key & 63)) & 1UL) != 0;
    }
}
