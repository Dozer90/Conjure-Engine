using System;
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// On InputProbe: synthetic input through every Input.Inject entry, read back through the frame snapshot, plus the
/// window half of Input. An injected event shows in the next frame's snapshot. Frame 10 checks the window queries
/// (input_gamepad_name, input_get_cursor_mode, input_set_cursor_mode, input_clipboard_get, input_clipboard_set; the
/// cursor mode and the clipboard are restored) and the refusals of invalid injections, then presses F9, mouse
/// Button8 and gamepad 3's DpadUp, moves the mouse and half pulls gamepad 3's left trigger (input_inject_key,
/// input_inject_mouse_button, input_inject_mouse_move, input_inject_gamepad_button, input_inject_gamepad_axis).
/// Frame 11 finds them pressed, frame 12 held, and releases them; frame 13 finds them released. None of these inputs
/// drives another script: CameraOrbit reads gamepad 0, the right mouse button and Q/E.
/// </summary>
public sealed class InputProbe : FeatureScript
{
    private const int InjectFrame = 10;
    private const int Pad = 3;
    private const float TriggerPull = 0.5f;
    private const string ClipboardProbe = "conjure feature_test clipboard";

    private static readonly Vector2 MouseTarget = new Vector2(123.0f, 45.0f);

    protected override void Tick(int frame, float deltaTime)
    {
        switch (frame)
        {
            case InjectFrame:
                ReportWindow();
                ReportRefusals();
                Input.Inject.Key(Key.F9, ButtonAction.Press);
                Input.Inject.MouseButton(MouseButton.Button8, ButtonAction.Press);
                Input.Inject.MouseMove(MouseTarget.X, MouseTarget.Y);
                Input.Inject.GamepadButton(Pad, GamepadButton.DpadUp, ButtonAction.Press);
                Input.Inject.GamepadAxis(Pad, GamepadAxis.LeftTrigger, TriggerPull);
                break;
            case InjectFrame + 1:
                ReportPressed();
                break;
            case InjectFrame + 2:
                ReportHeld();
                Input.Inject.Key(Key.F9, ButtonAction.Release);
                Input.Inject.MouseButton(MouseButton.Button8, ButtonAction.Release);
                Input.Inject.GamepadButton(Pad, GamepadButton.DpadUp, ButtonAction.Release);
                Input.Inject.GamepadAxis(Pad, GamepadAxis.LeftTrigger, 0.0f);
                break;
            case InjectFrame + 3:
                ReportReleased();
                break;
        }
    }

    private static void ReportWindow()
    {
        FeatureCheck.Run("InputProbe.gamepad_name", () =>
        {
            string?[] results = new string?[Input.GamepadCount];
            for (int index = 0; index < Input.GamepadCount; ++index)
            {
                string name = Input.GamepadName(index);
                bool connected = Input.IsGamepadConnected(index);
                results[index] = FeatureCheck.Equal(
                    "gamepad " + index + " (connected " + connected + ") has a name", name.Length > 0, connected);
            }
            return FeatureCheck.All(results);
        });
        FeatureCheck.Run("InputProbe.cursor_mode", () =>
        {
            CursorMode before = Input.CursorMode;
            try
            {
                Input.CursorMode = CursorMode.Hidden;
                return FeatureCheck.Equal("cursor mode read back", Input.CursorMode, CursorMode.Hidden);
            }
            finally
            {
                Input.CursorMode = before;
            }
        });
        FeatureCheck.Run("InputProbe.clipboard", () =>
        {
            string before = Input.Clipboard;
            try
            {
                Input.Clipboard = ClipboardProbe;
                return FeatureCheck.Equal("clipboard read back", Input.Clipboard, ClipboardProbe);
            }
            finally
            {
                Input.Clipboard = before;
            }
        });
    }

    private static void ReportRefusals()
    {
        FeatureCheck.Run("InputProbe.invalid_injection", () => FeatureCheck.All(
            FeatureCheck.Throws<ArgumentException>(
                "a NaN axis value", () => Input.Inject.GamepadAxis(Pad, GamepadAxis.LeftX, float.NaN)),
            FeatureCheck.Throws<ArgumentException>(
                "an infinite mouse position", () => Input.Inject.MouseMove(float.PositiveInfinity, 0.0f)),
            FeatureCheck.Throws<ArgumentException>(
                "gamepad index 4",
                () => Input.Inject.GamepadButton(Input.GamepadCount, GamepadButton.A, ButtonAction.Press)),
            FeatureCheck.Throws<ArgumentException>(
                "a key code no key has", () => Input.Inject.Key((Key)9999, ButtonAction.Press))));
    }

    private static void ReportPressed()
    {
        FeatureCheck.Run("InputProbe.key_pressed", () => FeatureCheck.All(
            FeatureCheck.Equal("F9 down", Input.IsKeyDown(Key.F9), true),
            FeatureCheck.Equal("F9 pressed", Input.IsKeyPressed(Key.F9), true),
            FeatureCheck.Equal("F9 held", Input.IsKeyHeld(Key.F9), false)));
        FeatureCheck.Run("InputProbe.mouse_button_pressed", () => FeatureCheck.All(
            FeatureCheck.Equal("Button8 down", Input.IsMouseButtonDown(MouseButton.Button8), true),
            FeatureCheck.Equal("Button8 pressed", Input.IsMouseButtonPressed(MouseButton.Button8), true)));
        FeatureCheck.Run("InputProbe.mouse_move", () =>
            FeatureCheck.Equal("mouse position", Input.MousePosition, MouseTarget));
        FeatureCheck.Run("InputProbe.gamepad_button_pressed", () => FeatureCheck.All(
            FeatureCheck.Equal("DpadUp down", Input.IsGamepadButtonDown(Pad, GamepadButton.DpadUp), true),
            FeatureCheck.Equal("DpadUp pressed", Input.IsGamepadButtonPressed(Pad, GamepadButton.DpadUp), true)));
        FeatureCheck.Run("InputProbe.gamepad_axis", () =>
            FeatureCheck.Equal("left trigger", Input.GamepadAxis(Pad, GamepadAxis.LeftTrigger), TriggerPull));
    }

    private static void ReportHeld()
    {
        FeatureCheck.Run("InputProbe.held", () => FeatureCheck.All(
            FeatureCheck.Equal("F9 held", Input.IsKeyHeld(Key.F9), true),
            FeatureCheck.Equal("F9 pressed again", Input.IsKeyPressed(Key.F9), false),
            FeatureCheck.Equal("Button8 held", Input.IsMouseButtonHeld(MouseButton.Button8), true),
            FeatureCheck.Equal("DpadUp held", Input.IsGamepadButtonHeld(Pad, GamepadButton.DpadUp), true)));
    }

    private static void ReportReleased()
    {
        FeatureCheck.Run("InputProbe.released", () => FeatureCheck.All(
            FeatureCheck.Equal("F9 down", Input.IsKeyDown(Key.F9), false),
            FeatureCheck.Equal("F9 released", Input.IsKeyReleased(Key.F9), true),
            FeatureCheck.Equal("Button8 released", Input.IsMouseButtonReleased(MouseButton.Button8), true),
            FeatureCheck.Equal("DpadUp released", Input.IsGamepadButtonReleased(Pad, GamepadButton.DpadUp), true),
            FeatureCheck.Equal("left trigger", Input.GamepadAxis(Pad, GamepadAxis.LeftTrigger), 0.0f)));
    }
}
