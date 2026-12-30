using Conjure.Components;
using Conjure.Interop;

namespace Conjure;

/// <summary>Controls the trail left by one moving object.</summary>
public readonly struct Trail
{
    /// <summary>The object that owns this trail.</summary>
    public readonly Entity Entity;

    /// <summary>Control the Trail on this object.</summary>
    public Trail(Entity entity)
    {
        Entity = entity;
    }

    /// <summary>Stop adding points without clearing the fading trail. Resume with a separate strip.</summary>
    public bool Emitting
    {
        get => Entity.GetComponent<TrailData>().Emitting;
        set
        {
            TrailData data = Entity.GetComponent<TrailData>();
            data.Emitting = value;
            Entity.SetComponent(data);
        }
    }

    /// <summary>Remove every sample immediately. Use this when jumping to a new position by script.</summary>
    public unsafe void Clear()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderTrailClear, NativeFunction.RenderTrailClear);
        NativeCheck.ThrowIfFailed(api->RenderTrailClear(Entity.Id), NativeFunction.RenderTrailClear);
    }
}
