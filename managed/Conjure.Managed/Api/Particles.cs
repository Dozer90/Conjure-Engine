using System;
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
        int status = api->RenderParticlesEmit(emitter.Id, count);
        if (NativeCheck.Is(status, BindingStatus.InvalidArgument))
        {
            throw new ArgumentOutOfRangeException(nameof(count), NativeCheck.ReadLastError(out _));
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.RenderParticlesEmit);
    }
}
