using System;
using System.Collections.Generic;
using System.Numerics;

namespace Conjure;

/// <summary>
/// One random stream for the game. It starts fresh each Play and continues across script reloads.
/// Calls are locked. For repeatable results, seed once and make the same calls in the same order.
/// </summary>
public static class Rng
{
    private const ulong Increment = 109; // PCG sequence 54
    private static readonly object Gate = new();
    private static ulong _state = FreshState();

    private static ulong FreshState() => (ulong)Random.Shared.NextInt64();

    internal static void BeginPlay()
    {
        lock (Gate)
        {
            _state = FreshState();
        }
    }

    /// <summary>Restart the game's stream with a known seed. Example: <c>Rng.Seed(42);</c></summary>
    public static void Seed(int seed)
    {
        lock (Gate)
        {
            _state = Increment + unchecked((uint)seed);
            Next();
        }
    }

    // PCG XSH RR 64/32. Keep the generator and its conversion to a 24-bit fraction independent of the runtime.
    private static uint Next()
    {
        ulong old = _state;
        _state = unchecked(old * 6364136223846793005UL + Increment);
        uint bits = unchecked((uint)(((old >> 18) ^ old) >> 27));
        return BitOperations.RotateRight(bits, (int)(old >> 59));
    }

    private static float Fraction() => (Next() >> 8) * (1f / 16777216f);

    private static uint Below(uint count)
    {
        // Discard the short remainder so each outcome has the same number of possible inputs.
        uint skip = unchecked(0u - count) % count;
        uint bits = 0;
        do
        {
            bits = Next();
        } while (bits < skip);
        return bits % count;
    }

    /// <summary>A number from zero up to, but never including, one.</summary>
    public static float Value
    {
        get
        {
            lock (Gate)
            {
                return Fraction();
            }
        }
    }

    /// <summary>
    /// Pick an integer from min up to, but excluding, maxExclusive. Roll a die with <c>Rng.Range(1, 7)</c>.
    /// Throws ArgumentOutOfRangeException if maxExclusive is less than or equal to min.
    /// </summary>
    public static int Range(int min, int maxExclusive)
    {
        ArgumentOutOfRangeException.ThrowIfLessThanOrEqual(maxExclusive, min);
        lock (Gate)
        {
            return (int)(min + (long)Below((uint)((long)maxExclusive - min)));
        }
    }

    /// <summary>
    /// Pick a number from min up to, but excluding, the larger maxExclusive. Equal bounds return min.
    /// Throws ArgumentOutOfRangeException for a non-finite bound or a maximum below the minimum.
    /// </summary>
    public static float Range(float min, float maxExclusive)
    {
        if (!float.IsFinite(min))
        {
            throw new ArgumentOutOfRangeException(nameof(min));
        }
        if (!float.IsFinite(maxExclusive) || maxExclusive < min)
        {
            throw new ArgumentOutOfRangeException(nameof(maxExclusive));
        }
        if (min == maxExclusive)
        {
            return min;
        }
        // Subtract in double even for opposite ends of the float range. Rounding can hit the open end.
        float result = (float)(min + ((double)maxExclusive - min) * Value);
        return result < maxExclusive ? result : MathF.BitDecrement(maxExclusive);
    }

    /// <summary>True with the given probability. <c>Rng.Chance(0.25f)</c> succeeds once in four on average.</summary>
    public static bool Chance(float probability) => Value < probability;

    /// <summary>Pick one element of a nonempty list. Example: <c>Rng.Pick(enemies)</c>.</summary>
    public static T Pick<T>(IReadOnlyList<T> items)
    {
        ArgumentNullException.ThrowIfNull(items);
        if (items.Count == 0)
        {
            throw new ArgumentException("Pick needs at least one item.", nameof(items));
        }
        return items[Range(0, items.Count)];
    }

    /// <summary>Reorder the items of a writable list in place. Example: <c>Rng.Shuffle(cards);</c></summary>
    public static void Shuffle<T>(IList<T> items)
    {
        ArgumentNullException.ThrowIfNull(items);
        for (int i = items.Count - 1; i > 0; --i)
        {
            int other = Range(0, i + 1);
            (items[i], items[other]) = (items[other], items[i]);
        }
    }

    /// <summary>A point spread uniformly through the unit disk around zero.</summary>
    public static Vector2 InsideCircle
    {
        get
        {
            lock (Gate)
            {
                while (true)
                {
                    float x = Fraction() * 2 - 1;
                    float y = Fraction() * 2 - 1;
                    if (x * x + y * y <= 1)
                    {
                        return new Vector2(x, y);
                    }
                }
            }
        }
    }

    /// <summary>A point spread uniformly through the unit ball around zero.</summary>
    public static Vector3 InsideSphere => Ball(false);

    /// <summary>A unit vector pointing in a random direction in 3D.</summary>
    public static Vector3 Direction => Ball(true);

    private static Vector3 Ball(bool direction)
    {
        lock (Gate)
        {
            while (true)
            {
                float x = Fraction() * 2 - 1;
                float y = Fraction() * 2 - 1;
                float z = Fraction() * 2 - 1;
                float squared = x * x + y * y + z * z;
                if (squared <= 1 && (!direction || squared > 0))
                {
                    Vector3 point = new(x, y, z);
                    return direction ? point / MathF.Sqrt(squared) : point;
                }
            }
        }
    }
}
