using System;
using System.Numerics;

namespace Conjure;

/// <summary>Shape progress from 0 to 1, or take one step toward a goal. Keep the result for the next frame.</summary>
public static class Ease
{
    /// <summary>Start slowly. For example, float height = Ease.In(progress) * 5f.</summary>
    public static float In(float t)
    {
        t = Math.Clamp(t, 0f, 1f);
        return t * t;
    }

    /// <summary>Finish slowly. Values outside the interval are clamped.</summary>
    public static float Out(float t) => 1f - In(1f - t);

    /// <summary>Start and finish slowly, reaching halfway at 0.5.</summary>
    public static float InOut(float t) => t < 0.5f ? 0.5f * In(2f * t) : 1f - 0.5f * In(2f - 2f * t);

    /// <summary>Move up to maxDelta. For example, x = Ease.MoveTowards(x, goal, speed * Time.DeltaTime).</summary>
    public static float MoveTowards(float from, float to, float maxDelta)
    {
        if (!(maxDelta > 0f))
        {
            return from;
        }
        return from < to ? Math.Min(from + maxDelta, to) : Math.Max(from - maxDelta, to);
    }

    /// <summary>Move up to maxDelta units along the line from one point to another.</summary>
    public static Vector2 MoveTowards(Vector2 from, Vector2 to, float maxDelta)
    {
        float distance = Vector2.Distance(from, to);
        return !(maxDelta > 0f) ? from : distance <= maxDelta ? to : from + (to - from) * (maxDelta / distance);
    }

    /// <summary>Move up to maxDelta units toward a point in space.</summary>
    public static Vector3 MoveTowards(Vector3 from, Vector3 to, float maxDelta)
    {
        float distance = Vector3.Distance(from, to);
        return !(maxDelta > 0f) ? from : distance <= maxDelta ? to : from + (to - from) * (maxDelta / distance);
    }

    /// <summary>
    /// Rotate along the shorter arc by at most maxRadians radians. A zero quaternion means identity.
    /// On arrival the result equals the supplied unit rotation, including its sign.
    /// </summary>
    public static Quaternion MoveTowards(Quaternion from, Quaternion to, float maxRadians)
    {
        // A unit rotation built from sine and cosine can be a few float rounding steps from length one.
        float lengthSquared = to.LengthSquared();
        Quaternion supplied = to;
        from = from.LengthSquared() > 0f ? Quaternion.Normalize(from) : Quaternion.Identity;
        to = lengthSquared > 0f ? Quaternion.Normalize(to) : Quaternion.Identity;
        Quaternion goal = MathF.Abs(lengthSquared - 1f) <= 1e-6f ? supplied : to;
        if (Quaternion.Dot(from, to) < 0f)
        {
            to = -to;
        }
        if (from == to)
        {
            return goal;
        }
        if (!(maxRadians > 0f))
        {
            return from;
        }
        // The chord stays accurate for small rotations whose dot product has rounded to one.
        float angle = 4f * MathF.Asin(Math.Min(1f, (to - from).Length() * 0.5f));
        return angle <= maxRadians ? goal : Quaternion.Normalize(Quaternion.Slerp(from, to, maxRadians / angle));
    }

    /// <summary>Move up to maxDelta along the line between two colours, including alpha.</summary>
    public static Color MoveTowards(Color from, Color to, float maxDelta)
    {
        Vector4 start = new(from.R, from.G, from.B, from.A);
        Vector4 end = new(to.R, to.G, to.B, to.A);
        float distance = Vector4.Distance(start, end);
        if (!(maxDelta > 0f) || distance <= maxDelta)
        {
            return maxDelta > 0f ? to : from;
        }
        Vector4 value = start + (end - start) * (maxDelta / distance);
        return new Color(value.X, value.Y, value.Z, value.W);
    }

    /// <summary>
    /// Ease toward a goal without passing it. Keep velocity between calls, starting at zero.
    /// For example, x = Ease.SmoothDamp(x, goal, ref speed, 0.2f). The last argument defaults to
    /// Time.DeltaTime, the fixed step inside OnFixedUpdate. A shorter smoothTime moves faster.
    /// </summary>
    public static float SmoothDamp(float from, float to, ref float velocity, float smoothTime, float? deltaTime = null)
    {
        float step = deltaTime ?? Time.DeltaTime;
        if (!(step > 0f))
        {
            return from;
        }
        if (!(smoothTime > 0f) || from == to)
        {
            velocity = 0;
            return to;
        }
        // Exact critically damped motion during this step, with the goal held still.
        double frequency = 2.0 / smoothTime;
        double decay = Math.Exp(-frequency * step);
        double offset = (double)from - to;
        double drift = (velocity + frequency * offset) * step;
        float next = (float)(to + (offset + drift) * decay);
        if (from < to ? next >= to : next <= to)
        {
            velocity = 0;
            return to;
        }
        velocity = (float)((velocity - frequency * drift) * decay);
        return next;
    }

    /// <summary>Smooth each axis using one persistent velocity. The step defaults to Time.DeltaTime.</summary>
    public static Vector2 SmoothDamp(Vector2 from, Vector2 to, ref Vector2 velocity, float smoothTime,
        float? deltaTime = null)
    {
        float step = deltaTime ?? Time.DeltaTime;
        return new Vector2(
            SmoothDamp(from.X, to.X, ref velocity.X, smoothTime, step),
            SmoothDamp(from.Y, to.Y, ref velocity.Y, smoothTime, step));
    }

    /// <summary>Smooth a point in space. Keep velocity between frames. The step defaults to Time.DeltaTime.</summary>
    public static Vector3 SmoothDamp(Vector3 from, Vector3 to, ref Vector3 velocity, float smoothTime,
        float? deltaTime = null)
    {
        float step = deltaTime ?? Time.DeltaTime;
        return new Vector3(
            SmoothDamp(from.X, to.X, ref velocity.X, smoothTime, step),
            SmoothDamp(from.Y, to.Y, ref velocity.Y, smoothTime, step),
            SmoothDamp(from.Z, to.Z, ref velocity.Z, smoothTime, step));
    }
}
