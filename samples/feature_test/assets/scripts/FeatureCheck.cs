using System;
using System.Collections.Generic;
using System.Globalization;
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// How the feature_test scripts report: every check goes through Conjure.Diagnostics.Check under a unique name
/// '&lt;Script&gt;.&lt;what&gt;', once, at the update its script names. Run evaluates a probe that returns null when
/// the check passed and a failure text naming the actual and the expected value otherwise; an exception the probe
/// throws fails the check with the exception's type and message, so no exception reaches the script guard (which
/// would log an ERROR). Equal, Near, AtLeast, Throws and the other helpers build those failure texts. Numbers are
/// written with the invariant culture.
/// </summary>
public static class FeatureCheck
{
    /// <summary>
    /// Evaluates 'probe' and reports the check 'name': passed when the probe returns null, failed with the returned
    /// text, or with "threw &lt;type&gt;: &lt;message&gt;" when the probe throws.
    /// </summary>
    public static void Run(string name, Func<string?> probe)
    {
        string? failure = null;
        try
        {
            failure = probe();
        }
        catch (Exception exception)
        {
            failure = "threw " + exception.GetType().Name + ": " + exception.Message;
        }
        Report(name, failure == null, failure ?? "");
    }

    /// <summary>
    /// Reports an informational record: passed, with 'detail' as its text.
    /// </summary>
    public static void Info(string name, string detail)
    {
        Report(name, true, detail);
    }

    /// <summary>
    /// Reports a failed check with 'detail' as its text (a state the sample must never reach).
    /// </summary>
    public static void Fail(string name, string detail)
    {
        Report(name, false, detail);
    }

    /// <summary>
    /// Null when every result is null, otherwise the failure texts joined with "; ".
    /// </summary>
    public static string? All(params string?[] results)
    {
        List<string> failures = new List<string>();
        foreach (string? result in results)
        {
            if (result != null)
            {
                failures.Add(result);
            }
        }
        return failures.Count == 0 ? null : string.Join("; ", failures);
    }

    /// <summary>
    /// Null when 'condition' holds, otherwise 'failure'.
    /// </summary>
    public static string? That(bool condition, string failure)
    {
        return condition ? null : failure;
    }

    /// <summary>
    /// Null when 'actual' equals 'expected', otherwise "&lt;what&gt;: actual &lt;a&gt;, expected &lt;e&gt;".
    /// </summary>
    public static string? Equal<T>(string what, T actual, T expected)
    {
        if (EqualityComparer<T>.Default.Equals(actual, expected))
        {
            return null;
        }
        return what + ": actual " + Text(actual) + ", expected " + Text(expected);
    }

    /// <summary>
    /// Null when 'actual' lies within 'tolerance' of 'expected', otherwise the failure text with both values.
    /// </summary>
    public static string? Near(string what, float actual, float expected, float tolerance)
    {
        if (MathF.Abs(actual - expected) <= tolerance)
        {
            return null;
        }
        return what + ": actual " + Text(actual) + ", expected " + Text(expected) + " within " + Text(tolerance);
    }

    /// <summary>
    /// Null when every component of 'actual' lies within 'tolerance' of 'expected', otherwise the failure text.
    /// </summary>
    public static string? Near(string what, Vector3 actual, Vector3 expected, float tolerance)
    {
        Vector3 difference = Vector3.Abs(actual - expected);
        if (difference.X <= tolerance && difference.Y <= tolerance && difference.Z <= tolerance)
        {
            return null;
        }
        return what + ": actual " + Text(actual) + ", expected " + Text(expected) + " within " + Text(tolerance);
    }

    /// <summary>
    /// Null when 'actual' is at least 'minimum', otherwise the failure text with both values.
    /// </summary>
    public static string? AtLeast(string what, float actual, float minimum)
    {
        if (actual >= minimum)
        {
            return null;
        }
        return what + ": actual " + Text(actual) + ", expected at least " + Text(minimum);
    }

    /// <summary>
    /// Null when 'action' throws a TException (or a type derived from it), otherwise the failure text naming what
    /// it did instead.
    /// </summary>
    public static string? Throws<TException>(string what, Action action) where TException : Exception
    {
        try
        {
            action();
        }
        catch (TException)
        {
            return null;
        }
        catch (Exception exception)
        {
            return what + ": actual " + exception.GetType().Name + " (" + exception.Message + "), expected "
                + typeof(TException).Name;
        }
        return what + ": actual no exception, expected " + typeof(TException).Name;
    }

    /// <summary>
    /// Null when 'entity' is alive, otherwise "entity '&lt;name&gt;' not found".
    /// </summary>
    public static string? Alive(Entity entity, string name)
    {
        return entity.IsAlive ? null : "entity '" + name + "' not found";
    }

    /// <summary>
    /// The angle in radians between two rotations (0 for the same rotation, whatever the sign of either quaternion).
    /// </summary>
    public static float AngleBetween(Quaternion a, Quaternion b)
    {
        float dot = MathF.Min(1.0f, MathF.Abs(Quaternion.Dot(Quaternion.Normalize(a), Quaternion.Normalize(b))));
        return 2.0f * MathF.Acos(dot);
    }

    /// <summary>
    /// A value as the failure texts write it: floats, vectors and colours with six significant digits in the invariant
    /// culture, strings quoted, null as "null".
    /// </summary>
    public static string Text<T>(T value)
    {
        switch (value)
        {
            case null:
                return "null";
            case string text:
                return "\"" + text + "\"";
            case float single:
                return single.ToString("G6", CultureInfo.InvariantCulture);
            case double precise:
                return precise.ToString("G9", CultureInfo.InvariantCulture);
            case Vector2 planar:
                return "(" + Text(planar.X) + ", " + Text(planar.Y) + ")";
            case Vector3 spatial:
                return "(" + Text(spatial.X) + ", " + Text(spatial.Y) + ", " + Text(spatial.Z) + ")";
            case Vector4 homogeneous:
                return "(" + Text(homogeneous.X) + ", " + Text(homogeneous.Y) + ", " + Text(homogeneous.Z) + ", "
                    + Text(homogeneous.W) + ")";
            case Quaternion rotation:
                return "(" + Text(rotation.X) + ", " + Text(rotation.Y) + ", " + Text(rotation.Z) + ", "
                    + Text(rotation.W) + ")";
            case Color colour:
                return "(" + Text(colour.R) + ", " + Text(colour.G) + ", " + Text(colour.B) + ", " + Text(colour.A)
                    + ")";
            case IFormattable formattable:
                return formattable.ToString(null, CultureInfo.InvariantCulture);
            default:
                return value.ToString() ?? "null";
        }
    }

    /// <summary>
    /// Records the check. A configuration without a check registry (Diagnostics.Check answers NotSupportedException)
    /// has nowhere to record it, so the check is dropped there rather than failing the script.
    /// </summary>
    private static void Report(string name, bool passed, string detail)
    {
        try
        {
            Diagnostics.Check(name, passed, detail);
        }
        catch (NotSupportedException)
        {
            // No check registry in this configuration: nothing records checks, and nothing reads them.
        }
    }
}
