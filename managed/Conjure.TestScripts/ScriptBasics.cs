using System;
using System.IO;
using System.Numerics;
using System.Threading.Tasks;
using Conjure;

namespace Conjure.TestScripts;

/// <summary>Checks both stick helpers against a frame supplied by the host.</summary>
public sealed class StickProbe : ScriptBehaviour
{
    public float X;
    public float Y;
    public float RightLength;
    public float Raw;
    public float Trigger;
    public float Boundary;
    public int Refusals;

    protected override void OnUpdate(float deltaTime)
    {
        Vector2 left = Input.LeftStick(3, 0.25f);
        X = left.X;
        Y = left.Y;
        Raw = Input.GamepadAxis(3, GamepadAxis.LeftX);
        Trigger = Input.GamepadAxis(3, GamepadAxis.RightTrigger);
        Boundary = Input.LeftStick(3, 0.5f).Length();
        RightLength = Input.RightStick(3).Length();
        Refusals = 0;
        foreach (float invalid in new[] { -0.1f, 1.0f, float.NaN, float.PositiveInfinity })
        {
            try
            {
                _ = Input.RightStick(3, invalid);
            }
            catch (ArgumentOutOfRangeException)
            {
                ++Refusals;
            }
        }
    }
}

/// <summary>Records a tap as press (1), release (2), and the current down level (4) for each device.</summary>
public sealed class FixedInputProbe : ScriptBehaviour
{
    public string Steps = "";
    public string Frames = "";

    private static int State(bool pressed, bool released, bool down) =>
        (pressed ? 1 : 0) | (released ? 2 : 0) | (down ? 4 : 0);

    private static string Sample()
    {
        int key = State(Input.IsKeyPressed(Key.Space), Input.IsKeyReleased(Key.Space), Input.IsKeyDown(Key.Space));
        int mouse = State(Input.IsMouseButtonPressed(MouseButton.Right), Input.IsMouseButtonReleased(MouseButton.Right),
            Input.IsMouseButtonDown(MouseButton.Right));
        int pad = State(Input.IsGamepadButtonPressed(3, GamepadButton.Y),
            Input.IsGamepadButtonReleased(3, GamepadButton.Y), Input.IsGamepadButtonDown(3, GamepadButton.Y));
        return $"{key}{mouse}{pad} ";
    }

    protected override void OnFixedUpdate(float fixedDeltaTime) => Steps += Sample();

    protected override void OnUpdate(float deltaTime) => Frames += Sample();
}

/// <summary>Checks public game-wide random calls from the same script assembly as a game.</summary>
public sealed class RngProbe : ScriptBehaviour
{
    public int RangeBounds;
    public long Before;
    public long First;
    public long Reloaded;
    public string Errors = "";
    public int Samples;
    public int Picked;
    public int RejectedShortRemainder;
    public string Shuffled = "";

    private static long Pair() => ((long)(Rng.Value * 16777216) << 24) | (long)(Rng.Value * 16777216);

    protected override void OnCreate()
    {
        Before = Pair();
        int[] items = [1, 2, 3, 4];
        Rng.Seed(42);
        Picked = Rng.Pick(items);
        RejectedShortRemainder = Rng.Range(int.MinValue, 1);
        Rng.Seed(42);
        Rng.Shuffle(items);
        Shuffled = string.Join(",", items);
        Errors = ProbeSupport.Catch(() => Rng.Range(4, 4)) + ","
            + ProbeSupport.Catch(() => Rng.Range(float.NaN, 2f)) + ","
            + ProbeSupport.Catch(() => Rng.Pick(Array.Empty<int>()));
        for (int i = 0; i < 256; ++i)
        {
            float value = Rng.Value;
            int face = Rng.Range(1, 7);
            int wide = Rng.Range(int.MinValue, int.MaxValue);
            float distance = Rng.Range(-1f, 1f);
            float close = Rng.Range(1f, MathF.BitIncrement(1f));
            float large = Rng.Range(float.MinValue, float.MaxValue);
            Vector2 disk = Rng.InsideCircle;
            Vector3 ball = Rng.InsideSphere;
            Vector3 forward = Rng.Direction;
            if (value >= 0 && value < 1 && face >= 1 && face <= 6 && wide < int.MaxValue
                && distance >= -1f && distance < 1f && close == 1f && float.IsFinite(large)
                && disk.LengthSquared() <= 1f && ball.LengthSquared() <= 1f
                && MathF.Abs(forward.Length() - 1f) < 0.00001f && Rng.Chance(1f) && !Rng.Chance(0f))
            {
                ++Samples;
            }
        }
        Rng.Seed(42);
        First = Pair();
    }

    protected override void OnReload()
    {
        Reloaded = Pair();
    }

    protected override void OnStart()
    {
        if (Rng.Range(3.5f, 3.5f) == 3.5f &&
            ProbeSupport.Catch(() => Rng.Range(2f, 1f)) == "ArgumentOutOfRangeException" &&
            ProbeSupport.Catch(() => Rng.Range(1f, float.PositiveInfinity)) == "ArgumentOutOfRangeException" &&
            ProbeSupport.Catch(() => Rng.Range(float.NegativeInfinity, 1f)) == "ArgumentOutOfRangeException" &&
            ProbeSupport.Catch(() => Rng.Range(3, 2)) == "ArgumentOutOfRangeException")
        {
            RangeBounds = 1;
        }
    }
}

/// <summary>Records callback order, the two clocks and the lifetime of a timer handle.</summary>
public sealed class TimerProbe : ScriptBehaviour
{
    public string Trace = "";
    public string Errors = "";
    public int Repeats;
    public int Real;
    public int Running;
    public int Throws;
    public int Updates;
    public bool Fault;
    private Timer _repeat;
    private Timer _later;

    protected override void OnCreate()
    {
        Errors = ProbeSupport.Catch(() => After(-1, () => { })) + ","
            + ProbeSupport.Catch(() => Every(0, () => { })) + ","
            + ProbeSupport.Catch(() => After(float.NaN, () => { })) + ","
            + ProbeSupport.Catch(() => Every(1, null!));
        if (Fault)
        {
            _repeat = Every(0.25f, () =>
            {
                ++Throws;
                throw new InvalidOperationException("timer fault");
            });
            return;
        }
        After(0, () =>
        {
            Trace += "A";
            _later.Stop();
            _later.Stop();
            After(0, () => Trace += "B");
        });
        _later = After(0, () => Trace += "cancelled");
        _repeat = Every(0.5f, () =>
        {
            if (++Repeats == 2)
            {
                _repeat.Stop();
            }
        });
        Every(0.5f, () => ++Real, unscaled: true);
    }

    protected override void OnStart()
    {
        Trace += "S";
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
        Trace += "U";
        Running = _repeat.IsRunning ? 1 : 0;
    }

    protected override void OnReload()
    {
        After(0, () => Trace += "R");
    }
}

/// <summary>A timer has an owner even without a per-frame method.</summary>
public sealed class DelayedProbe : ScriptBehaviour
{
    public int Calls;

    protected override void OnCreate()
    {
        After(0.5f, () => ++Calls);
    }
}

/// <summary>Runs only against the isolated directory provided by the native test.</summary>
public sealed class SaveProbe : ScriptBehaviour
{
    public int Before;
    public int Passed;
    public int Text;
    public int Frame;
    public string Stored = "";

    protected override void OnCreate()
    {
        Before = Save.GetInt("score", -1);
        Stored = Save.GetString("player", "new");
        Save.Set("score", 41);
        Save.Set("score", 42);
        Save.Set("sound", true);
        Save.Set("speed", 1.25f);
        Save.Set("player", "Río");
        Save.Set("old", 1);
        Save.Delete("old");
        Save.Set("bad", float.NaN);
        if (Save.Has("score") && !Save.Has("old") && !Save.Has("bad") &&
            Save.GetInt("score") == 42 && Save.GetBool("sound") && Save.GetFloat("speed") == 1.25f &&
            Save.GetString("player") == "Río" && Save.GetString("speed", "wrong type") == "wrong type")
        {
            Passed = 1;
        }

        if (!Save.WriteText("../outside", "changed") && !Save.WriteText("NUL.txt", "blocked") &&
            !Save.WriteText("end.", "blocked") && Save.ReadText("absent", "default") == "default" &&
            Save.WriteText("level.json", "{}") && Save.WriteText("level.json", "[\"λ\"]") &&
            Save.ReadText("level.json") == "[\"λ\"]")
        {
            Text = 1;
        }
    }

    protected override void OnUpdate(float deltaTime)
    {
        Save.Set("score", 42 + ++Frame);
    }

    protected override void OnDestroy()
    {
        Save.Set("stopped", true);
    }
}

/// <summary>Queue changes once. Each update asks for confirmation, including retries with no new Set.</summary>
public sealed class SaveResultProbe : ScriptBehaviour
{
    public int Score;
    public bool Oversize;
    public bool Worker;
    public int Saved = -1;
    public int Cached;
    public string Reason = "";

    protected override void OnCreate()
    {
        if (Score > 0)
        {
            Save.Set("best", Score);
            Save.Delete("old");
        }
        if (Oversize)
        {
            Save.Set("large", new string('x', 1024 * 1024));
        }
    }

    private static (bool Saved, string Reason) Confirm()
    {
        bool saved = Save.TryFlush(out string reason);
        return (saved, reason);
    }

    protected override void OnUpdate(float deltaTime)
    {
        Cached = Save.GetInt("best", -1);
        (bool saved, string reason) = Worker ? Task.Run(Confirm).GetAwaiter().GetResult() : Confirm();
        Saved = saved ? 1 : 0;
        Reason = reason;
    }
}

/// <summary>Both calls finish their callback before the game or Play stops.</summary>
public sealed class QuitProbe : ScriptBehaviour
{
    private bool _returned;

    protected override void OnUpdate(float deltaTime)
    {
        Application.Quit();
        Application.Quit();
        _returned = true;
    }

    protected override void OnDestroy()
    {
        Log.Warn(_returned ? "QuitProbe destroyed after return" : "QuitProbe destroyed inside callback");
    }
}

/// <summary>Exercises the value helpers in a game script, including the fixed-step default.</summary>
public sealed class EaseProbe : ScriptBehaviour
{
    public int Arrived;
    public int Curves;
    public int Moves;
    public int Rotation;
    public int Damp;
    public int Fixed;

    protected override void OnCreate()
    {
        if (Ease.In(-1f) == 0 && Ease.Out(2f) == 1 && Ease.In(0.5f) == 0.25f &&
            Ease.Out(0.5f) == 0.75f && Ease.InOut(0.25f) == 0.125f &&
            Ease.InOut(0.5f) == 0.5f && Ease.InOut(0.75f) == 0.875f)
        {
            Curves = 1;
        }
        Vector2 xy = Ease.MoveTowards(Vector2.Zero, new Vector2(3, 4), 2.5f);
        Vector3 xyz = Ease.MoveTowards(Vector3.Zero, Vector3.UnitZ, 3);
        Color tint = Ease.MoveTowards(Color.Transparent, Color.Black, 0.25f);
        if (xy == new Vector2(1.5f, 2) && xyz == Vector3.UnitZ && tint == new Color(0, 0, 0, 0.25f) &&
            Ease.MoveTowards(2f, -2f, 1f) == 1f && Ease.MoveTowards(2f, 3f, -1f) == 2f &&
            Ease.MoveTowards(2f, 3f, 4f) == 3f)
        {
            Moves = 1;
        }
        Quaternion goal = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI * 1.5f);
        Quaternion step = Ease.MoveTowards(Quaternion.Identity, goal, MathF.PI / 4);
        Quaternion expected = Quaternion.CreateFromAxisAngle(Vector3.UnitY, -MathF.PI / 4);
        Quaternion arrived = Ease.MoveTowards(step, goal, MathF.PI);
        if (arrived == goal && Ease.MoveTowards(arrived, goal, 0.1f) == goal &&
            Ease.MoveTowards(Quaternion.Identity, new Quaternion(0, 0, 0, -2), 0.1f) == -Quaternion.Identity)
        {
            Arrived = 1;
        }
        if (MathF.Abs(Quaternion.Dot(step, expected)) > 0.99999f &&
            MathF.Abs(step.Length() - 1f) < 0.00001f &&
            Ease.MoveTowards(default(Quaternion), Quaternion.Identity, 0) == Quaternion.Identity)
        {
            Rotation = 1;
        }
        float speed = 0;
        float next = Ease.SmoothDamp(0, 1, ref speed, 1, 0.5f);
        Vector2 v2 = Vector2.Zero;
        Vector3 v3 = Vector3.Zero;
        Vector2 a = Ease.SmoothDamp(Vector2.Zero, Vector2.UnitX, ref v2, 1, 0.5f);
        Vector3 b = Ease.SmoothDamp(Vector3.Zero, -Vector3.UnitZ, ref v3, 1, 0.5f);
        float fast = 100;
        if (MathF.Abs(next - 0.2642411f) < 0.00001f && speed > 0 && v2.X == speed && v3.Z == -speed &&
            a.X == next && a.Y == 0 && b.Z == -next && Ease.SmoothDamp(next, 1, ref speed, 1, 0) == next &&
            speed == v2.X && Ease.SmoothDamp(0, 1, ref fast, 1, 0.5f) == 1 && fast == 0)
        {
            Damp = 1;
        }
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        float first = 0;
        float other = 0;
        float value = Ease.SmoothDamp(0, 1, ref first, 1);
        if (value > 0 && value == Ease.SmoothDamp(0, 1, ref other, 1, fixedDeltaTime))
        {
            Fixed = 1;
        }
    }
}

/// <summary>Windowed size and title, followed by a fullscreen round trip.</summary>
public sealed class WindowProbe : ScriptBehaviour
{
    public string Before = "";
    public int Passed;

    protected override void OnCreate()
    {
        Before = GameWindow.Title;
        GameWindow.IsFullscreen = false;
        GameWindow.Size = (812, 477);
        GameWindow.Title = "Café λ";
        if (GameWindow.Size != (812, 477) || GameWindow.Title != "Café λ")
        {
            return;
        }
        GameWindow.IsFullscreen = true;
        if (!GameWindow.IsFullscreen)
        {
            return;
        }
        GameWindow.IsFullscreen = false;
        try
        {
            GameWindow.Size = (0, 20);
        }
        catch (ArgumentOutOfRangeException)
        {
            if (!GameWindow.IsFullscreen && GameWindow.Size == (812, 477))
            {
                Passed = 1;
            }
        }
    }
}

/// <summary>Read before Set, optionally keeping the file locked throughout the first read.</summary>
public sealed class FirstReadProbe : ScriptBehaviour
{
    public string FileName = "";
    public int Before;

    protected override void OnCreate()
    {
        using FileStream? held = FileName.Length == 0 ? null :
            File.Open(FileName, FileMode.Open, FileAccess.Read, FileShare.None);
        Before = Save.GetInt("original", -1);
    }

    protected override void OnUpdate(float deltaTime) => Save.Set("new", 7);
}

/// <summary>Check both numeric conversions, including the upper limit that rounds past int.MaxValue.</summary>
public sealed class NumericSaveProbe : ScriptBehaviour
{
    public int Passed;

    protected override void OnCreate()
    {
        Save.Set("whole", 7f);
        Save.Set("int", 13);
        Save.Set("minimum", -2147483648f);
        Save.Set("maximum", 2147483520f);
        Save.Set("tooBig", 2147483648f);
        Save.Set("tooSmall", MathF.BitDecrement(-2147483648f));
        Save.Set("fraction", 3.25f);
        Save.Set("string", "2");
        if (Save.GetFloat("int") == 13f && Save.GetInt("whole") == 7 &&
            Save.GetInt("minimum") == int.MinValue && Save.GetInt("maximum") == 2147483520 &&
            Save.GetInt("tooBig", 1) == 1 && Save.GetInt("tooSmall", 2) == 2 && Save.GetInt("fraction", 3) == 3 &&
            Save.GetFloat("string", 4f) == 4f && Save.GetInt("string", 5) == 5 &&
            Save.GetInt("storedFloat") == -8 && Save.GetFloat("storedInt") == 42f)
        {
            Passed = 1;
        }
    }
}

/// <summary>All Save calls on a worker must leave settings and text alone.</summary>
public sealed class WorkerSaveProbe : ScriptBehaviour
{
    public int Passed;

    protected override void OnCreate()
    {
        Save.Set("keep", 21);
        bool safe = Task.Run(() =>
        {
            bool refused = !Save.WriteText("worker.txt", "bad") && Save.ReadText("worker.txt", "absent") == "absent";
            Save.Set("extra", true);
            Save.Delete("keep");
            return refused && !Save.Has("keep") && Save.GetInt("keep", 9) == 9;
        }).GetAwaiter().GetResult();
        Passed = safe && Save.GetInt("keep") == 21 && !Save.Has("extra") ? 1 : 0;
    }
}

/// <summary>The last requested size waits until the game leaves fullscreen.</summary>
public sealed class FullscreenSizeProbe : ScriptBehaviour
{
    public int Passed;

    protected override void OnCreate()
    {
        GameWindow.IsFullscreen = false;
        GameWindow.Size = (799, 513);
        GameWindow.IsFullscreen = true;
        var full = GameWindow.Size;
        GameWindow.Size = (530, 414);
        GameWindow.Size = (730, 469);
        GameWindow.Size = full;
        bool waited = GameWindow.IsFullscreen && GameWindow.Size == full;
        GameWindow.IsFullscreen = false;
        bool restored = GameWindow.Size == (730, 469);
        GameWindow.Size = (800, 500);
        GameWindow.IsFullscreen = true;
        GameWindow.IsFullscreen = false;
        Passed = waited && restored && GameWindow.Size == (800, 500) ? 1 : 0;
    }
}
