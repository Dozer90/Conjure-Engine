namespace Conjure;

// Mirrors platform::gamepad_button.
/// <summary>
/// Gamepad buttons: bit index of the frame block's gamepad masks.
/// </summary>
public enum GamepadButton : byte
{
    A = 0,
    B,
    X,
    Y,
    LeftBumper,
    RightBumper,
    Back,
    Start,
    Guide,
    LeftThumb,
    RightThumb,
    DpadUp,
    DpadRight,
    DpadDown,
    DpadLeft,
}

// Mirrors platform::gamepad_axis.
/// <summary>
/// Gamepad axes; triggers are reported in [0, 1].
/// </summary>
public enum GamepadAxis : byte
{
    LeftX = 0,
    LeftY,
    RightX,
    RightY,
    LeftTrigger,
    RightTrigger,
}
