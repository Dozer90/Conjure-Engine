using System;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// Triggers bursts on objects with a Particle Emitter.
/// </summary>
public static class Particles
{
    /// <summary>
    /// Ask for 1 to 4096 particles at this object's current position and rotation. Each call keeps its own pose
    /// until the next fixed step, unless the emitter teleports. A full pool drops excess particles.
    /// On an object created inside a component query, bursts wait for the query to close and use the
    /// pose at their turn in the queue. An invalid count still throws immediately.
    /// A time scale of zero, a disabled emitter, or an object switched off directly or through a parent
    /// ignores the request.
    /// </summary>
    /// <exception cref="ArgumentOutOfRangeException">The count is outside 1 to 4096.</exception>
    /// <exception cref="EntityNotAliveException">The object no longer exists.</exception>
    /// <exception cref="ConjureNativeException">The object has no Particle Emitter.</exception>
    /// <exception cref="InvalidOperationException">Called outside the main thread or an allowed phase.</exception>
    /// <exception cref="NotSupportedException">Particle emission is unavailable.</exception>
    public static unsafe void Emit(Entity emitter, int count)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->RenderParticlesEmit, NativeFunction.RenderParticlesEmit);
        // Native validation rejects an invalid count before looking up the target.
        if (count is >= 1 and <= 4096 &&
            ReservedWrites.TryDefer(emitter, (emitter, count), static s => Emit(s.emitter, s.count)))
        {
            return;
        }
        int status = api->RenderParticlesEmit(emitter.Id, count);
        if (NativeCheck.Is(status, BindingStatus.InvalidArgument))
        {
            throw new ArgumentOutOfRangeException(nameof(count), NativeCheck.ReadLastError(out _));
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.RenderParticlesEmit);
    }
}
