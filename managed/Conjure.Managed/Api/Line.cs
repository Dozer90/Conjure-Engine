using System;
using System.Numerics;
using Conjure.Interop;

namespace Conjure;

/// <summary>Controls the path of the Line on one object.</summary>
public readonly struct Line
{
    /// <summary>The object that owns the Line.</summary>
    public readonly Entity Entity;

    /// <summary>Control the Line on this object.</summary>
    public Line(Entity entity)
    {
        Entity = entity;
    }

    /// <summary>
    /// Replace the path with up to 1,024 local points. The call copies the points immediately.
    /// Pass an empty span to draw the saved points again. Switching the component off clears the override.
    /// </summary>
    /// <exception cref="ArgumentOutOfRangeException">More than 1,024 points.</exception>
    public unsafe void SetPoints(ReadOnlySpan<Vector3> points)
    {
        if (points.Length > 1024)
        {
            throw new ArgumentOutOfRangeException(nameof(points), points.Length, "A Line accepts up to 1,024 points.");
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderLineSetPoints, NativeFunction.RenderLineSetPoints);
        fixed (Vector3* data = points)
        {
            int status = api->RenderLineSetPoints(Entity.Id, data, points.Length);
            NativeCheck.ThrowIfFailed(status, NativeFunction.RenderLineSetPoints);
        }
    }
}
